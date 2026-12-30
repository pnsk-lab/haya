#include "x64.h"

/* A destination-width operation is sufficient when both inputs are
   representable. This also covers idioms such as checked size_t + 1. */
static bool fits(Node *n, int bits, bool uns) {
    if (n->kind == N_INT) {
        if (n->ty->is_unsigned || n->val >= 0)
            return (uint64_t)n->val <= (UINT64_MAX >> (64 - bits + !uns));
        return !uns && n->val >= (INT64_MIN >> (64 - bits));
    }
    if (uns && !n->ty->is_unsigned)
        return false;
    return 8 * n->ty->size + (!uns && n->ty->is_unsigned) <= bits;
}

/* Keep promoted locals in place. The register allocator reserves RAX,
   RCX, RDX, RSI and RDI for instruction selection. */
static bool local(Node *n) {
    return n->kind == N_VAR && !n->var->sym && !n->var->is_vla && !n->var->asm_register;
}

static int read_local(CG *g, Node *n, int reg) {
    if (n->var->reg)
        return n->var->reg;
    load(g, reg, RBP, -n->var->offset, (int)n->ty->size, n->ty->is_unsigned);
    return reg;
}

typedef struct {
    int rhs;        /* left input is always in RAX */
    int base, disp; /* destination address */
} Operands;

/* Evaluate each operand once. Spill only when a subsequent expression
   might clobber the result. A null b is an immediate folded into ADD/SUB. */
static Operands operands(CG *g, Node *a, Node *b, Node *ptr) {
    Operands args = {RCX, RDI, 0};
    int address = 0;
    if (ptr && !local(ptr) && !(ptr->kind == N_ADDR && ptr->lhs->kind == N_VAR)) {
        gen_expr(g, ptr);
        address = slot(g, 8, 8);
        store(g, RBP, -address, RAX, 8);
    }
    gen_expr(g, a);
    if (b && b->kind == N_INT) {
        imm(g, RCX, b->val);
    } else if (b && local(b)) {
        args.rhs = read_local(g, b, RCX);
    } else if (b) {
        int left = slot(g, 8, 8);
        store(g, RBP, -left, RAX, 8);
        gen_expr(g, b);
        mov(g, RCX, RAX);
        load(g, RAX, RBP, -left, 8, true);
    }
    if (!ptr) return args;
    if (address)
        load(g, RDI, RBP, -address, 8, true);
    else if (local(ptr))
        args.base = read_local(g, ptr, RDI);
    else if (ptr->lhs->var->sym)
        address_symbol(g, RDI, ptr->lhs->var->sym);
    else {
        args.base = RBP;
        args.disp = -ptr->lhs->var->offset;
    }
    return args;
}

static void upper(CG *g, int high, int low, bool uns) {
    if (uns) {
        alu(g, X_XOR, high, high, false);
    } else {
        mov(g, high, low);
        shift(g, X_SAR, high, 63, true);
    }
}

/* Form the untruncated result in RDX:RAX. For mixed multiplication,
   sign-extending one factor subtracts the other from the upper word
   when that factor is negative. */
static void wide_op(CG *g, NodeKind op, int rhs, bool ua, bool ub) {
    if (op != N_MUL) {
        upper(g, RDX, RAX, ua);
        upper(g, RSI, rhs, ub);
        alu(g, op == N_ADD ? X_ADD : X_SUB, RAX, rhs, true);
        alu(g, op == N_ADD ? X_ADC : X_SBB, RDX, RSI, true);
    } else if (ua == ub) {
        rr(g, 0xf7, true, ua ? 4 : 5, rhs); /* mulq / imulq */
    } else {
        upper(g, RSI, ua ? rhs : RAX, false);
        alu(g, X_AND, RSI, ua ? RAX : rhs, true);
        rr(g, 0xf7, true, 4, rhs);
        alu(g, X_SUB, RDX, RSI, true);
    }
}

/* The discarded bits must all be zero (unsigned) or copies of the
   retained sign bit (signed). Compare the full 128-bit value so that
   a wrapped product cannot look representable by its low word alone. */
static void check_width(CG *g, int bits, bool uns) {
    if (uns) {
        if (bits == 64) {
            test_reg(g, RDX, true);
        } else {
            shift(g, X_SHR, RAX, bits, true);
            alu(g, X_OR, RAX, RDX, true);
        }
    } else {
        upper(g, RCX, RAX, false);
        alu(g, X_XOR, RDX, RCX, true);
        if (bits < 64) {
            if (bits > 1)
                shift(g, X_SAR, RAX, bits - 1, true);
            alu(g, X_XOR, RAX, RCX, true);
            alu(g, X_OR, RAX, RDX, true);
        }
    }
    setcc(g, CC_NE, RAX);
}

void gen_overflow(CG *g, Node *n) {
    int mark = g->used;
    Node *a = n->lhs, *b = a->next, *third = b->next;
    bool store_result = n->builtin == BI_OVERFLOW;
    Type *out = store_result ? third->ty->base : third->ty;
    int bits = store_result ? 8 * (int)out->size : (int)third->val;
    bool uns = out->is_unsigned;
    bool direct = (bits == 8 || bits == 16 || bits == 32 || bits == 64) &&
                  fits(a, bits, uns) && fits(b, bits, uns);
    bool immediate = direct && n->op != N_MUL && bits >= 32 && b->kind == N_INT &&
                     (bits == 32 || b->val == (int32_t)b->val);
    Operands args = operands(g, a, immediate ? NULL : b, store_result ? third : NULL);
    if (immediate) {
        alui(g, n->op == N_ADD ? X_ADD : X_SUB, RAX, (int32_t)b->val, bits == 64);
    } else if (direct) {
        if (bits == 16) emit(g, 0x66);
        if (n->op == N_MUL)
            rr(g, bits == 8 ? 0xf6 : 0xf7, bits == 64, uns ? 4 : 5, args.rhs);
        else
            rr(g, (n->op == N_ADD ? 0 : 0x28) + (bits != 8), bits == 64, args.rhs, RAX);
    } else {
        wide_op(g, n->op, args.rhs, a->ty->is_unsigned, b->ty->is_unsigned);
    }
    /* Even on overflow the builtin stores the converted value. MOV
       preserves the arithmetic flags needed by the direct case. */
    if (store_result)
        store(g, args.base, args.disp, RAX, (int)out->size);
    if (direct)
        setcc(g, uns ? CC_B : CC_O, RAX);
    else
        check_width(g, bits, uns);
    g->used = mark;
}
