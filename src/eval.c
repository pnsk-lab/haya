#include "parse.h"

#include <float.h>

/* The AST already carries the usual arithmetic conversions. Keep integers
   normalized after each operation, including intermediate unsigned wraps.
   The host and the targets use two's complement and x87 long double. */
static int64_t narrow(Type *ty, uint64_t bits) {
    if (ty->kind == TY_BOOL)
        return bits != 0;
    switch (ty->size) {
    case 1: return ty->is_unsigned ? (uint8_t)bits : (int8_t)bits;
    case 2: return ty->is_unsigned ? (uint16_t)bits : (int16_t)bits;
    case 4: return ty->is_unsigned ? (int64_t)(uint32_t)bits : (int32_t)bits;
    default: return (int64_t)bits;
    }
}

static long double rounded(Type *ty, long double x) {
    if (ty->kind == TY_FLOAT)
        return (float)x;
    if (ty->kind == TY_DOUBLE)
        return (double)x;
    return x;
}

static bool eval(Node *n, Constant *v, unsigned depth);

/* Compute an lvalue's address without reading the stored value. An ELF
   relocation can represent one symbol plus a signed byte displacement. */
static bool address(Node *n, Constant *v, unsigned depth) {
    if (depth > 2048)
        return false;
    switch (n->kind) {
    case N_VAR:
        /* A TLS object's address is relative to the executing thread,
           so it cannot initialize a pointer in static or TLS data. */
        v->sym = n->var->sym;
        v->i = 0;
        return v->sym && v->sym->kind != SYM_TLS;
    case N_DEREF:
        return eval(n->lhs, v, depth + 1);
    case N_MEMBER:
        if (n->field->bitfield || !address(n->lhs, v, depth + 1))
            return false;
        v->i = narrow(v->sym ? ptrdiff_type() : size_type(),
                      (uint64_t)v->i + (uint64_t)n->field->offset);
        return true;
    case N_COMPOUND:
        return !n->lhs && address(n->rhs, v, depth + 1);
    default:
        return false;
    }
}

static bool boolean(Type *ty, Constant *v) {
    if (v->sym) {
        if (ty->kind != TY_PTR || v->sym->weak)
            return false;
        v->sym = NULL;
        v->i = 1;
    } else if (is_complex(ty)) {
        v->i = v->f != 0 || v->im != 0;
    } else if (int128(ty)) {
        v->i = v->i || v->hi;
    } else {
        v->i = floating(ty) ? v->f != 0 : v->i != 0;
    }
    return true;
}

static bool convert(Type *from, Type *to, Constant *v) {
    if (to->kind == TY_BOOL)
        return boolean(from, v);
    if (v->sym)
        return to->kind == TY_PTR || (integer(to) && to->size == size_type()->size);

    /* Conversion from real to complex supplies positive imaginary zero.
       For the reverse conversion (except _Bool) the imaginary part drops. */
    if (is_complex(to)) {
        to = to->base;
        v->im = is_complex(from) ? rounded(to, v->im) : 0;
    }
    if (is_complex(from))
        from = from->base;
    if (int128(to) || (int128(from) && floating(to)))
        return eval128(N_CAST, from, to, v, NULL);
    if (floating(to)) {
        if (!floating(from))
            v->f = from->is_unsigned ? (long double)(uint64_t)v->i : (long double)v->i;
        v->f = rounded(to, v->f);
        return true;
    }
    if (!integer(to) && to->kind != TY_PTR)
        return false;
    if (floating(from)) {
        /* Check the truncated value's range before any host FP-to-int cast.
           A negative fraction with magnitude < 1 converts to unsigned zero. */
        long double limit = (long double)(1ULL << (to->size * 8 - 1));
        if (to->is_unsigned) {
            if (!(v->f > -1 && v->f < 2 * limit))
                return false;
            v->i = (int64_t)(uint64_t)v->f;
        } else {
            if (!(v->f > -limit - 1 && v->f < limit))
                return false;
            v->i = (int64_t)v->f;
        }
    }
    v->i = narrow(to, (uint64_t)v->i);
    return true;
}

static bool reloc_op(Node *n, Constant *a, Constant *b) {
    uint64_t x = (uint64_t)a->i;
    uint64_t y = (uint64_t)b->i;
    if (n->kind == N_ADD && !(a->sym && b->sym)) {
        if (!a->sym)
            a->sym = b->sym;
        a->i = narrow(ptrdiff_type(), x + y);
        return true;
    }
    if (n->kind == N_SUB && !b->sym) {
        a->i = narrow(ptrdiff_type(), x - y);
        return true;
    }

    /* A common symbol cancels in a pointer difference or comparison.
       Unrelated symbols might alias or be one-past and adjacent. */
    if (a->sym != b->sym) {
        if (n->kind != N_EQ && n->kind != N_NE)
            return false;
        if (a->sym && b->sym)
            return false;
        Constant *addr = a->sym ? a : b;
        Type *ty = a->sym ? n->lhs->ty : n->rhs->ty;
        if ((a->sym ? y : x) || !boolean(ty, addr))
            return false;
        a->i = n->kind == N_NE;
        return true;
    }

    a->sym = NULL;
    switch (n->kind) {
    case N_SUB: a->i = narrow(n->ty, x - y); return true;
    case N_EQ: a->i = x == y; return true;
    case N_NE: a->i = x != y; return true;
    default: break;
    }
    if (n->lhs->ty->kind != TY_PTR)
        return false;
    switch (n->kind) {
    case N_LT: a->i = a->i < b->i; return true;
    case N_LE: a->i = a->i <= b->i; return true;
    case N_GT: a->i = a->i > b->i; return true;
    case N_GE: a->i = a->i >= b->i; return true;
    default: return false;
    }
}

static bool int_op(Node *n, Constant *a, Constant *b) {
    Type *ty = n->lhs->ty;
    bool uns = ty->is_unsigned || ty->kind == TY_PTR;
    uint64_t x = (uint64_t)a->i, y = (uint64_t)b->i, r;
    switch (n->kind) {
    case N_ADD: r = x + y; break;
    case N_SUB: r = x - y; break;
    case N_MUL: r = x * y; break;
    case N_DIV: case N_MOD:
        if (!y || (!uns && b->i == -1 && a->i == (ty->size == 8 ? INT64_MIN : INT32_MIN)))
            return false;
        if (uns)
            r = n->kind == N_DIV ? x / y : x % y;
        else
            r = (uint64_t)(n->kind == N_DIV ? a->i / b->i : a->i % b->i);
        break;
    case N_SHL: case N_SHR:
        if (y >= (uint64_t)ty->size * 8)
            return false;
        if (n->kind == N_SHL)
            r = x << y;
        else
            r = uns ? x >> y : (uint64_t)(a->i >> y);
        break;
    case N_BITAND: r = x & y; break;
    case N_BITOR: r = x | y; break;
    case N_BITXOR: r = x ^ y; break;
    case N_EQ: r = x == y; break;
    case N_NE: r = x != y; break;
    case N_LT: r = uns ? x < y : a->i < b->i; break;
    case N_LE: r = uns ? x <= y : a->i <= b->i; break;
    case N_GT: r = uns ? x > y : a->i > b->i; break;
    case N_GE: r = uns ? x >= y : a->i >= b->i; break;
    default: return false;
    }
    a->i = narrow(n->ty, r);
    return true;
}

/* Produce IEEE infinity or a quiet NaN for static initializers such as
   1.0 / -0.0. Never execute a zero division in the compiler itself. */
static long double fp_div_zero(long double x, long double y) {
    if (x != x)
        return x; /* preserve an existing NaN */
    unsigned char *p = (unsigned char *)&x;
    unsigned char *q = (unsigned char *)&y;
    unsigned char sign = (p[9] ^ q[9]) & 128;
    uint64_t mantissa = x == 0 ? 3ULL << 62 : 1ULL << 63;
    memcpy(p, &mantissa, 8);
    p[8] = 255;
    p[9] = 127 | sign;
    return x;
}

static long double real_op(TypeKind k, NodeKind op, long double x, long double y) {
    /* Round once, in the precision of the source operation. */
#define REAL_OP(op) (k == TY_FLOAT ? (float)x op (float)y : \
                     k == TY_DOUBLE ? (double)x op (double)y : x op y)
    if (op == N_ADD) return REAL_OP(+);
    if (op == N_SUB) return REAL_OP(-);
    if (op == N_MUL) return REAL_OP(*);
    return y == 0 ? fp_div_zero(x, y) : REAL_OP(/);
#undef REAL_OP
}

static bool float_op(Node *n, Constant *a, Constant *b) {
    long double x = a->f, y = b->f;
    switch (n->kind) {
    case N_ADD: case N_SUB: case N_MUL: case N_DIV:
        a->f = real_op(n->lhs->ty->kind, n->kind, x, y);
        break;
    case N_EQ: a->i = x == y; break;
    case N_NE: a->i = x != y; break;
    case N_LT: a->i = x < y; break;
    case N_LE: a->i = x <= y; break;
    case N_GT: a->i = x > y; break;
    case N_GE: a->i = x >= y; break;
    default: return false;
    }
    return true;
}

/* Complex multiply and divide use x87 products as in the backend. Even
   the square of a binary64 subnormal fits in this format. For extended
   operands keep a separate exponent until the final result is known. */
static int exponent(long double *x) {
    unsigned char *p = (unsigned char *)x;
    return ((p[9] & 127) << 8) | p[8];
}

static void set_exponent(long double *x, int e) {
    unsigned char *p = (unsigned char *)x;
    p[8] = (unsigned char)e;
    p[9] = (unsigned char)((p[9] & 128) | (e >> 8));
}

static int normalize(long double *x) {
    if (*x == 0)
        return -65536; /* a zero product cannot set the scale */
    int shift = 0;
    if (!exponent(x)) {
        *x *= 0x1p64L;
        shift = 64;
    }
    int e = exponent(x) - 16383 - shift;
    set_exponent(x, 16383);
    return e;
}

/* x is zero or a normal finite value. Use one arithmetic rounding step
   when scaling down into the subnormal range. */
static long double scaled(long double x, int delta) {
    if (!delta || x == 0)
        return x;
    int e = exponent(&x) + delta;
    if (e <= -64)
        return x * 0;
    if (e <= 0) {
        set_exponent(&x, e + 64);
        return x * 0x1p-64L;
    }
    if (e >= 0x7fff) {
        uint64_t infinity = 1ULL << 63;
        memcpy(&x, &infinity, 8);
        e = 0x7fff;
    }
    set_exponent(&x, e);
    return x;
}

static long double products(long double a, long double b, long double c, long double d,
                            bool subtract, int *scale) {
    int p = normalize(&a) + normalize(&b);
    int q = normalize(&c) + normalize(&d);
    *scale = p > q ? p : q;
    long double x = scaled(a * b, p - *scale);
    long double y = scaled(c * d, q - *scale);
    return subtract ? x - y : x + y;
}

static bool infinite(long double x) {
    return x > LDBL_MAX || x < -LDBL_MAX;
}

static long double direction(long double x, bool inf_pair) {
    if (!inf_pair && x == x)
        return x;
    long double magnitude = infinite(x) ? 1 : 0;
    return ((unsigned char *)&x)[9] & 128 ? -magnitude : magnitude;
}

/* An intermediate infinity times zero can obscure the direction of a
   complex infinity. Recover it with signed unit components, keeping
   the zero signs of a finite value divided by an infinite one. */
static void recover_infinity(Constant *v, bool divide, long double a, long double b,
                             long double c, long double d) {
    bool x = infinite(a) || infinite(b), y = infinite(c) || infinite(d);
    if (!x && !y)
        return;
    if (divide && (x == y || (x ? c != c || d != d : a != a || b != b)))
        return;
    a = direction(a, x);
    b = direction(b, x);
    c = direction(c, y);
    d = direction(d, y);
    long double factor = divide && y ? 0 : fp_div_zero(1, 0);
    v->f = factor * (divide ? a * c + b * d : a * c - b * d);
    v->im = factor * (divide ? b * c - a * d : b * c + a * d);
}

static bool complex_op(Node *n, Constant *v, Constant *rhs) {
    Type *base = n->lhs->ty->base;
    long double a = v->f, b = v->im, c = rhs->f, d = rhs->im;
    if (n->kind == N_EQ || n->kind == N_NE) {
        v->i = (a == c && b == d) == (n->kind == N_EQ);
        return true;
    }
    if (n->kind == N_ADD || n->kind == N_SUB) {
        v->f = real_op(base->kind, n->kind, a, c);
        v->im = real_op(base->kind, n->kind, b, d);
        return true;
    }
    bool divide = n->kind == N_DIV;
    if (!divide && n->kind != N_MUL)
        return false;
    if (divide && c == 0 && d == 0) {
        v->f = fp_div_zero(a, c);
        v->im = fp_div_zero(b, c);
    } else if (base->kind == TY_LDOUBLE && exponent(&a) < 0x7fff &&
               exponent(&b) < 0x7fff && exponent(&c) < 0x7fff && exponent(&d) < 0x7fff) {
        int re, im, den = 0;
        long double x = products(a, c, b, d, !divide, &re);
        long double y = products(b, c, a, d, divide, &im);
        if (divide) {
            long double z = products(c, c, d, d, false, &den);
            x /= z;
            y /= z;
        }
        v->f = scaled(x, re - den);
        v->im = scaled(y, im - den);
    } else if (divide) {
        long double den = c * c + d * d;
        v->f = rounded(base, (a * c + b * d) / den);
        v->im = rounded(base, (b * c - a * d) / den);
    } else {
        v->f = rounded(base, a * c - b * d);
        v->im = rounded(base, b * c + a * d);
    }
    if (v->f != v->f && v->im != v->im)
        recover_infinity(v, divide, a, b, c, d);
    return true;
}

static bool builtin(Node *n, Constant *v, unsigned depth) {
    if (n->builtin == BI_CONSTANT_P || n->builtin == BI_OBJECT_SIZE ||
        n->builtin == BI_OVERFLOW_P) {
        v->sym = NULL;
        return fold_builtin(n, &v->i);
    }
    if (!n->lhs || n->lhs->next || !eval(n->lhs, v, depth + 1) || v->sym)
        return false;

    if (floating(n->lhs->ty)) {
        /* Byte 9 of an x87 extended value holds the sign, even for -0/NaN. */
        unsigned char *p = (unsigned char *)&v->f;
        switch (n->builtin) {
        case BI_ISNAN: v->i = v->f != v->f; return true;
        case BI_ISINF: v->i = v->f > LDBL_MAX || v->f < -LDBL_MAX; return true;
        case BI_ISFINITE: v->i = v->f <= LDBL_MAX && v->f >= -LDBL_MAX; return true;
        case BI_SIGNBIT: v->i = p[9] >> 7; return true;
        case BI_FABS: p[9] &= 127; return true;
        default: return false;
        }
    }

    uint64_t x = (uint64_t)v->i;
    int width = (int)n->lhs->ty->size * 8;
    int count = 0;
    switch (n->builtin) {
    case BI_BSWAP: {
        uint64_t r = 0;
        for (int i = 0; i < width; i += 8)
            r = (r << 8) | ((x >> i) & 255);
        v->i = narrow(n->ty, r);
        return true;
    }
    case BI_CLZ:
        if (!x)
            return false;
        while ((x >> (width - count - 1)) == 0)
            count++;
        break;
    case BI_CTZ: case BI_FFS:
        if (!x) {
            if (n->builtin == BI_FFS)
                break;
            return false;
        }
        while (((x >> count) & 1) == 0)
            count++;
        count += n->builtin == BI_FFS;
        break;
    case BI_POPCOUNT:
        while (x) {
            x &= x - 1;
            count++;
        }
        break;
    default:
        return false;
    }
    v->i = count;
    return true;
}

/* v holds the left operand. Logical operators only visit a live RHS. */
static bool combine(Node *n, Constant *v, unsigned depth) {
    if (n->kind == N_LAND || n->kind == N_LOR) {
        if (!boolean(n->lhs->ty, v))
            return false;
        if (v->i == (n->kind == N_LOR))
            return true;
        return eval(n->rhs, v, depth + 1) && boolean(n->rhs->ty, v);
    }
    Constant rhs;
    if (!eval(n->rhs, &rhs, depth + 1))
        return false;
    if (v->sym || rhs.sym)
        return reloc_op(n, v, &rhs);
    if ((n->kind == N_SHL || n->kind == N_SHR) && int128(n->rhs->ty) && rhs.hi)
        return false;
    if (int128(n->lhs->ty))
        return eval128(n->kind, n->lhs->ty, n->ty, v, &rhs);
    if (is_complex(n->lhs->ty))
        return complex_op(n, v, &rhs);
    if (floating(n->lhs->ty))
        return float_op(n, v, &rhs);
    return int_op(n, v, &rhs);
}

/* A flat expression in the source can contain arbitrarily many terms
   without nested parentheses. Spill long left spines to an explicit
   stack, preserving evaluation order and all intermediate conversions. */
static bool chain(Node *n, Constant *v, unsigned depth) {
    Vec ops = {0};
    do {
        push(&ops, n);
        n = n->lhs;
    } while (n->kind >= N_ADD && n->kind <= N_LOR);
    if (!eval(n, v, depth + 1))
        return false;
    while (ops.len)
        if (!combine(ops.data[--ops.len], v, depth))
            return false;
    return true;
}

static bool eval(Node *n, Constant *v, unsigned depth) {
    if (!n || depth > 2048)
        return false;
    if (n->kind >= N_ADD && n->kind <= N_LOR) {
        if (depth >= 256)
            return chain(n, v, depth);
        return eval(n->lhs, v, depth + 1) && combine(n, v, depth);
    }

    switch (n->kind) {
    case N_INT:
        v->sym = NULL;
        v->i = narrow(n->ty, (uint64_t)n->val);
        if (int128(n->ty))
            v->hi = n->hi;
        return true;
    case N_FLOAT:
        v->sym = NULL;
        v->f = rounded(n->ty, n->fval);
        return true;
    case N_COMPLEX: {
        Constant imag;
        if (!eval(n->lhs, v, depth + 1) || !eval(n->rhs, &imag, depth + 1))
            return false;
        v->im = imag.f;
        return true;
    }
    case N_VAR: case N_DEREF: case N_MEMBER: case N_COMPOUND:
        /* A GNU union cast is a temporary initialized with one store.
           The selected member keeps the original value, including any
           relocation. Other members would require representation punning. */
        if (n->kind == N_MEMBER && n->lhs->kind == N_CAST &&
            n->lhs->ty->kind == TY_UNION && !n->field->bitfield &&
            !n->ty->is_volatile && !n->ty->is_atomic) {
            Node *tmp = n->lhs->lhs;
            Node *store = tmp->kind == N_COMPOUND ? tmp->lhs : NULL;
            if (store && store->kind == N_ASSIGN && store->lhs->kind == N_MEMBER &&
                store->lhs->field == n->field && store->lhs->lhs->kind == N_VAR &&
                tmp->rhs->kind == N_VAR && tmp->rhs->var == store->lhs->lhs->var)
                return eval(store->rhs, v, depth + 1);
        }
        if (n->kind == N_MEMBER && is_complex(n->lhs->ty)) {
            if (!eval(n->lhs, v, depth + 1))
                return false;
            if (n->field->offset)
                v->f = v->im;
            return true;
        }
        return (n->ty->kind == TY_ARRAY || n->ty->kind == TY_FUNC)
            && address(n, v, depth + 1);
    case N_LABEL_ADDR:
        v->sym = n->label->sym;
        v->i = 0;
        return v->sym != NULL;
    case N_ADDR:
        return address(n->lhs, v, depth + 1);
    case N_CAST:
        return eval(n->lhs, v, depth + 1) && convert(n->lhs->ty, n->ty, v);
    case N_NEG: case N_BITNOT:
        if (!eval(n->lhs, v, depth + 1) || v->sym)
            return false;
        if (int128(n->ty))
            return eval128(n->kind, n->lhs->ty, n->ty, v, NULL);
        if (is_complex(n->ty)) {
            if (n->kind == N_NEG)
                v->f = -v->f;
            v->im = -v->im; /* GNU ~z conjugates z */
        } else if (floating(n->ty))
            v->f = -v->f;
        else {
            uint64_t x = (uint64_t)v->i;
            v->i = narrow(n->ty, n->kind == N_NEG ? -x : ~x);
        }
        return true;
    case N_NOT:
        if (!eval(n->lhs, v, depth + 1) || !boolean(n->lhs->ty, v))
            return false;
        v->i = !v->i;
        return true;
    case N_COND:
        if (!eval(n->ctrl->cond, v, depth + 1) || !boolean(n->ctrl->cond->ty, v))
            return false;
        return eval(v->i ? n->ctrl->then : n->ctrl->els, v, depth + 1);
    case N_BUILTIN:
        return builtin(n, v, depth);
    default:
        return false;
    }
}

bool evaluate(Node *expr, Constant *out) {
    Constant tmp;
    if (!out)
        out = &tmp;
    if (!eval(expr, out, 0))
        return false;
    if (!int128(expr->ty))
        out->hi = 0;
    return true;
}

/* An expression can fold to an integer without being an ISO integer
   constant expression. Pointer differences and floating operations, for
   example, are useful in initializers but cannot supply an enum value.
   Skip unevaluated alternatives just as the evaluator does. */
static bool integer_operands(Node *n) {
    for (;;) {
        if (!integer(n->ty))
            return false;
        if (n->kind == N_INT || n->kind == N_BUILTIN)
            return true;
        if (n->kind == N_CAST && n->lhs->kind == N_FLOAT)
            return true;
        if (n->kind == N_COND || n->kind == N_LAND || n->kind == N_LOR) {
            Node *test = n->kind == N_COND ? n->ctrl->cond : n->lhs;
            Constant c;
            if (!integer_operands(test) || !evaluate(test, &c))
                return false;
            if (n->kind == N_COND)
                n = c.i || c.hi ? n->ctrl->then : n->ctrl->els;
            else if ((c.i || c.hi) == (n->kind == N_LOR))
                return true;
            else
                n = n->rhs;
        } else if (n->kind >= N_ADD && n->kind <= N_GE) {
            if (!integer_operands(n->rhs))
                return false;
            n = n->lhs;
        } else if (n->kind == N_CAST || n->kind == N_NEG ||
                   n->kind == N_BITNOT || n->kind == N_NOT) {
            n = n->lhs;
        } else {
            return false;
        }
    }
}

bool integer_constant(Node *n, Constant *out) {
    Constant tmp;
    if (!out)
        out = &tmp;
    return integer(n->ty) && evaluate(n, out) && !out->sym &&
           (!opt.std || opt.std[0] != 'c' || integer_operands(n));
}

static Node *require_integer(Parser *p, Constant *v) {
    Node *n = cond_expr(p);
    if (!integer_constant(n, v))
        error_tok(n->tok, "expected an integer constant expression");
    return n;
}

bool const_truth(Parser *p) {
    Constant v;
    require_integer(p, &v);
    return v.i || v.hi;
}

int64_t const_expr(Parser *p) {
    Constant v;
    Node *n = require_integer(p, &v);
    if (v.hi && (n->ty->is_unsigned || v.hi != UINT64_MAX || v.i >= 0))
        error_tok(n->tok, "integer constant exceeds 64 bits in this context");
    return v.i;
}
