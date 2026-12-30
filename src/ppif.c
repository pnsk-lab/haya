#include "pp.h"
#include "literals.h"

/* C 6.10.1 evaluates all integer types in the intmax_t/uintmax_t domain.
   Keep the bit pattern unsigned so host arithmetic never incurs signed
   overflow, even while diagnosing a source expression that overflows. */
typedef struct {
    uint64_t bits;
    bool uns;
} Value;

typedef struct {
    Token *next;
    Token *end;
    int depth;
} Cursor;

enum {
    COMMA = 1, CONDITIONAL, LOG_OR, LOG_AND, BIT_OR, BIT_XOR, BIT_AND,
    EQUALITY, RELATIONAL, SHIFT, ADD, MULTIPLY, PREFIX
};

static int precedence(int op) {
    switch (op) {
    case ',': return COMMA;
    case '?': return CONDITIONAL;
    case TK_OR: return LOG_OR;
    case TK_AND: return LOG_AND;
    case '|': return BIT_OR;
    case '^': return BIT_XOR;
    case '&': return BIT_AND;
    case TK_EQ: case TK_NE: return EQUALITY;
    case '<': case '>': case TK_LE: case TK_GE: return RELATIONAL;
    case TK_SHL: case TK_SHR: return SHIFT;
    case '+': case '-': return ADD;
    case '*': case '/': case '%': return MULTIPLY;
    default: return 0;
    }
}

static Value value(uint64_t bits, bool uns) {
    Value v = {bits, uns};
    return v;
}

static void overflow(Token *op) {
    warn_tok(op, "integer overflow in #if expression");
}

#define SIGN_BIT (1ULL << 63)

static Value binary(Token *op, Value a, Value b, bool live) {
    uint64_t x = a.bits, y = b.bits, r;
    int64_t sx = (int64_t)x, sy = (int64_t)y;
    bool uns = a.uns || b.uns;

    switch (op->kind) {
    case ',':
        if (live && opt.std && opt.std[0] == 'c')
            warn_tok(op, "comma operator in #if expression");
        return b;
    case TK_OR:  return value(x || y, false);
    case TK_AND: return value(x && y, false);
    case TK_EQ:  return value(x == y, false);
    case TK_NE:  return value(x != y, false);
    case '<':    return value(uns ? x < y : sx < sy, false);
    case '>':    return value(uns ? x > y : sx > sy, false);
    case TK_LE:  return value(uns ? x <= y : sx <= sy, false);
    case TK_GE:  return value(uns ? x >= y : sx >= sy, false);
    case TK_SHL: case TK_SHR:
        /* Shifts keep the type of the left operand. */
        if (!live)
            return value(0, a.uns);
        if (y >= 64)
            error_tok(op, "shift count outside 0..63 in #if expression");
        if (op->kind == TK_SHR)
            return value(a.uns ? x >> y : (uint64_t)(sx >> y), a.uns);
        r = x << y;
        if (!a.uns && ((int64_t)r >> y) != sx)
            overflow(op);
        return value(r, a.uns);
    }

    if (!live)
        return value(0, uns);
    switch (op->kind) {
    case '|': return value(x | y, uns);
    case '^': return value(x ^ y, uns);
    case '&': return value(x & y, uns);
    case '+':
        r = x + y;
        if (!uns && (~(x ^ y) & (x ^ r) & SIGN_BIT))
            overflow(op);
        return value(r, uns);
    case '-':
        r = x - y;
        if (!uns && ((x ^ y) & (x ^ r) & SIGN_BIT))
            overflow(op);
        return value(r, uns);
    case '*':
        if (!uns && x) {
            uint64_t ax = sx < 0 ? -x : x;
            uint64_t ay = sy < 0 ? -y : y;
            uint64_t limit = (sx < 0) != (sy < 0) ? SIGN_BIT : SIGN_BIT - 1;
            if (ay > limit / ax)
                overflow(op);
        }
        return value(x * y, uns);
    case '/': case '%':
        if (!y)
            error_tok(op, "division by zero in #if expression");
        if (uns)
            return value(op->kind == '/' ? x / y : x % y, true);
        if (x == SIGN_BIT && sy == -1) {
            if (op->kind == '/')
                overflow(op);
            return value(op->kind == '/' ? SIGN_BIT : 0, false);
        }
        return value((uint64_t)(op->kind == '/' ? sx / sy : sx % sy), false);
    default:
        error_tok(op, "unknown operator in #if expression");
    }
}

static void expect(Cursor *p, int kind) {
    if (p->next == p->end || p->next->kind != kind)
        error_tok(p->next == p->end ? p->end - 1 : p->next,
                  "expected '%c' in #if expression", kind);
    p->next++;
}

/* Parse even discarded operands. A ternary needs both operand types to
   compute its result type, but only one arm may report arithmetic errors. */
static Value expression(Cursor *p, int min, bool live) {
    if (p->next == p->end)
        error_tok(p->end - 1, "missing operand in #if expression");
    Token *t = p->next++;
    if (++p->depth > 1024)
        error_tok(t, "#if expression is nested too deeply");

    Value v;
    switch (t->kind) {
    case TK_ID:
        v = value(0, false);
        break;
    case TK_NUM: case TK_CHAR: {
        Number n;
        decode_pp_number(t, &n);
        if (n.kind >= LIT_FLOAT)
            error_tok(t, "floating constant in #if expression");
        v = value(n.i, n.kind == LIT_ULLONG);
        break;
    }
    case '(':
        v = expression(p, COMMA, live);
        expect(p, ')');
        break;
    case '+': case '-': case '!': case '~':
        v = expression(p, PREFIX, live);
        if (t->kind == '-') {
            if (live && !v.uns && v.bits == SIGN_BIT)
                overflow(t);
            v.bits = -v.bits;
        } else if (t->kind == '!')
            v = value(!v.bits, false);
        else if (t->kind == '~')
            v.bits = ~v.bits;
        break;
    default:
        error_tok(t, "expected integer expression in #if");
    }

    while (p->next != p->end) {
        Token *op = p->next;
        int prec = precedence(op->kind);
        if (prec < min)
            break;
        p->next++;
        if (prec == CONDITIONAL) {
            Value yes = expression(p, COMMA, live && v.bits);
            expect(p, ':');
            Value no = expression(p, CONDITIONAL, live && !v.bits);
            v = value(v.bits ? yes.bits : no.bits, yes.uns || no.uns);
        } else {
            bool rhs = live && !(prec == LOG_OR && v.bits)
                            && !(prec == LOG_AND && !v.bits);
            Value b = expression(p, prec + 1, rhs);
            v = binary(op, v, b, live);
        }
    }
    p->depth--;
    return v;
}

bool pp_if(Token *tokens, int count) {
    if (count <= 0)
        fatal("empty #if expression");
    Cursor p = {tokens, tokens + count, 0};
    Value result = expression(&p, COMMA, true);
    if (p.next != p.end)
        error_tok(p.next, "unexpected token in #if expression");
    return result.bits != 0;
}
