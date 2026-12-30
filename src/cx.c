#include "x64.h"

/* An in-memory complex value is a pair of adjacent real values. Private
   scratch needs the alignment of a component, independent of any extra
   alignment requested for a typedef. Displacements are relative to RBP. */
static int pair_slot(CG *g, Type *ty) {
    return -slot(g, (int)ty->size, ty->base->align);
}

static void copy_pair(CG *g, Type *ty, int dst) {
    int size = (int)ty->size;
    int width = size < 16 ? size : 16;
    for (int i = 0; i < size; i += width) {
        xmm_load(g, 0, RAX, i, width);
        xmm_store(g, RBP, dst + i, 0, width);
    }
}

static int snapshot(CG *g, Type *ty) {
    int dst = pair_slot(g, ty);
    copy_pair(g, ty, dst);
    return dst;
}

static void component(CG *g, Type *real, int base, int d) {
    if (real->kind == TY_LDOUBLE)
        rm(g, 0xdb, false, 5, base, d); /* fld tbyte */
    else
        xmm_load(g, 0, base, d, (int)real->size);
}

void cx_pair(CG *g, Node *n) {
    Type *real = n->ty->base;
    int dst = pair_slot(g, n->ty);
    gen_expr(g, n->lhs);
    gen_store(g, real, RBP, dst);
    gen_expr(g, n->rhs);
    gen_store(g, real, RBP, dst + (int)real->size);
    lea(g, RAX, RBP, dst);
}

void cx_cast(CG *g, Type *from, Type *to) {
    if (from->kind == to->kind || to->kind == TY_VOID)
        return;
    if (is_complex(to)) {
        Type *out = to->base;
        int dst = pair_slot(g, to);
        int im = dst + (int)out->size;
        if (is_complex(from)) {
            Type *in = from->base;
            mov(g, RDI, RAX);
            component(g, in, RDI, 0);
            fp_cast(g, in, out);
            gen_store(g, out, RBP, dst);
            component(g, in, RDI, (int)in->size);
            fp_cast(g, in, out);
            gen_store(g, out, RBP, im);
        } else {
            fp_cast(g, from, out);
            gen_store(g, out, RBP, dst);
            rr(g, 0x0f57, false, 0, 0); /* xorps, positive zero */
            xmm_store(g, RBP, im, 0, (int)out->size);
        }
        lea(g, RAX, RBP, dst);
        return;
    }
    Type *in = from->base;
    if (to->kind == TY_BOOL) {
        mov(g, RDI, RAX);
        component(g, in, RDI, 0);
        fp_cast(g, in, to);
        mov(g, RSI, RAX);
        component(g, in, RDI, (int)in->size);
        fp_cast(g, in, to);
        alu(g, X_OR, RAX, RSI, false);
    } else {
        component(g, in, RAX, 0);
        fp_cast(g, in, to);
    }
}

void cx_unary(CG *g, NodeKind op, Type *ty) {
    int dst = snapshot(g, ty);
    int size = (int)ty->base->size;
    int sign = size == 16 ? 9 : size - 1;
    /* Complementing the sign bit also handles signed zero and NaN. */
    for (int i = op == N_NEG ? 0 : size; i < size * 2; i += size) {
        rm(g, 0x80, false, 6, RBP, dst + i + sign);
        emit(g, 0x80);
    }
    lea(g, RAX, RBP, dst);
}

static void ext(CG *g, unsigned opcode) {
    emit(g, opcode >> 8);
    emit(g, opcode & 255);
}

static void push_at(CG *g, int size, int reg, int d) {
    if (size == 16)
        rm(g, 0xdb, false, 5, reg, d);
    else
        rm(g, size == 4 ? 0xd9 : 0xdd, false, 0, reg, d);
}

static void pop_at(CG *g, int size, int reg, int d) {
    if (size == 16)
        rm(g, 0xdb, false, 7, reg, d);
    else
        rm(g, size == 4 ? 0xd9 : 0xdd, false, 3, reg, d);
}

static void push_real(CG *g, int size, int d) {
    push_at(g, size, RBP, d);
}

static void pop_real(CG *g, int size, int d) {
    pop_at(g, size, RBP, d);
}

static void product(CG *g, int size, int a, int b) {
    push_real(g, size, a);
    push_real(g, size, b);
    ext(g, 0xdec9); /* fmulp */
}

/* Native extended intermediates have enough exponent range for products
   of any two binary32 or binary64 components. For long double, keep a
   separate exponent per product until the final rounding. Scaling an
   entire pair together could discard a small but significant component. */
static void scale(CG *g, int reg, int temp) {
    store(g, RBP, temp, reg, 4);
    rm(g, 0xdb, false, 0, RBP, temp); /* fild dword */
    ext(g, 0xd9c9); /* fxch */
    ext(g, 0xd9fd); /* fscale */
    ext(g, 0xddd9); /* fstp st(1) */
}

/* The private 16-byte snapshots have a spare dword after each extended
   real. Store the exponent there. A zero component gets an exponent low
   enough that no zero product can dominate a nonzero product. */
static void split_extended(CG *g, int src, int temp) {
    Jump loop = {0};
    lea(g, RDI, RBP, src);
    lea(g, RSI, RBP, src + 64);
    imm(g, RCX, -65536);
    bind_jump(g, &loop);
    load(g, RAX, RDI, 8, 2, true);
    alui(g, X_AND, RAX, 0x7fff, false);
    alui(g, X_SUB, RAX, 0x3fff, false);
    load(g, RDX, RDI, 0, 8, true);
    test_reg(g, RDX, true);
    rr(g, 0x0f44, false, RAX, RCX); /* cmovz */
    store(g, RDI, 12, RAX, 4);
    rr(g, 0xf7, false, 3, RAX); /* neg eax */
    push_at(g, 16, RDI, 0);
    scale(g, RAX, temp);
    pop_at(g, 16, RDI, 0);
    alui(g, X_ADD, RDI, 16, true);
    alu(g, X_CMP, RDI, RSI, true);
    jcc(g, CC_NE, &loop);
}

/* Compute a*b +/- c*d. For long double, EDX is the result's scale
   exponent. Each scaled significand is small enough to square safely. */
static void dot(CG *g, int size, int a, int b, int c, int d, bool sub, int temp) {
    if (size == 16) {
        load(g, RAX, RBP, a + 12, 4, true);
        rm(g, 0x03, false, RAX, RBP, b + 12); /* add */
        load(g, RCX, RBP, c + 12, 4, true);
        rm(g, 0x03, false, RCX, RBP, d + 12);
        mov(g, RDX, RAX);
        alu(g, X_CMP, RAX, RCX, false);
        rr(g, 0x0f4c, false, RDX, RCX); /* cmovl, max exponent */
        alu(g, X_SUB, RAX, RDX, false);
        alu(g, X_SUB, RCX, RDX, false);
    }
    product(g, size, a, b);
    if (size == 16)
        scale(g, RAX, temp);
    product(g, size, c, d);
    if (size == 16)
        scale(g, RCX, temp);
    ext(g, sub ? 0xdee9 : 0xdec1); /* fsubp / faddp */
}

/* If both components became NaN, an infinite direction can have been
   lost to 0*infinity or infinity/infinity. On this cold path construct a
   pair of signed unit directions and recompute the limiting result.
   The snapshots are consecutive. The four slots just before them hold
   each infinity mapped to +/-1 and every other component to +/-0. */
static void recover(CG *g, bool div, int size, int dst, int src, Jump *done) {
    for (int i = 0; i < 2; i++) {
        push_real(g, size, dst + i * size);
        ext(g, 0xdfe8); /* fucomip st, st */
        jcc(g, CC_NP, done);
    }
    int stride = 4 * size;
    Jump loop = {0}, keep = {0}, lhs = {0}, rhs = {0};
    lea(g, RDI, RBP, src);
    lea(g, RSI, RBP, src + stride);
    alu(g, X_XOR, RDX, RDX, false);
    bind_jump(g, &loop);
    push_at(g, size, RDI, 0);
    ext(g, 0xd9e5); /* fxam */
    ext(g, 0xdfe0); /* fnstsw ax */
    mov(g, RCX, RAX);
    alui(g, X_AND, RCX, 0x200, false);
    shift(g, X_SHL, RCX, 22, false); /* C1 -> binary32 sign */
    alui(g, X_AND, RAX, 0x4500, false);
    if (!div) {
        /* A NaN next to a finite component represents signed zero in
           the direction calculation for infinity multiplication. */
        alui(g, X_CMP, RAX, 0x100, false);
        jcc(g, CC_NE, &keep);
        ext(g, 0xddd8);
        store(g, RDI, 0, RCX, 4);
        push_at(g, 4, RDI, 0);
        bind_jump(g, &keep);
    }
    if (size == 16) {
        rm(g, 0xdb, false, 0, RDI, 12); /* restore the original exponent */
        ext(g, 0xd9c9);
        ext(g, 0xd9fd);
        ext(g, 0xddd9);
    }
    pop_at(g, size, RDI, 0);
    alui(g, X_CMP, RAX, 0x500, false);
    setcc(g, CC_E, RAX);
    alu(g, X_ADD, RDX, RDX, false);
    alu(g, X_OR, RDX, RAX, false); /* one infinity bit per component */
    rr(g, 0x69, false, RAX, RAX);
    emit32(g, 0x3f800000); /* 0.0f or 1.0f */
    alu(g, X_OR, RAX, RCX, false);
    store(g, RDI, -stride, RAX, 4);
    if (size != 4) {
        push_at(g, 4, RDI, -stride);
        pop_at(g, size, RDI, -stride);
    }
    alui(g, X_ADD, RDI, size, true);
    alu(g, X_CMP, RDI, RSI, true);
    jcc(g, CC_NE, &loop);

    test_reg(g, RDX, false);
    jcc(g, CC_E, done);
    lea(g, RDI, RBP, src);
    lea(g, RSI, RBP, src + 2 * size);
    imm(g, RAX, 0x7f800000); /* positive infinity */
    alui(g, X_CMP, RDX, 4, false);
    jcc(g, CC_B, &lhs);
    alui(g, X_SUB, RDI, stride, true);
    bind_jump(g, &lhs);
    mov(g, RCX, RDX);
    alui(g, X_AND, RCX, 3, false);
    jcc(g, CC_E, &rhs);
    if (div) {
        alui(g, X_CMP, RDX, 4, false);
        jcc(g, CC_AE, done); /* infinity / infinity */
        alu(g, X_XOR, RAX, RAX, false); /* finite / infinity */
    }
    alui(g, X_SUB, RSI, stride, true);
    bind_jump(g, &rhs);

    store(g, RBP, dst, RAX, 4);
    push_real(g, 4, dst);
    for (int i = 0; i < 2; i++) {
        push_at(g, size, RDI, i * size);
        push_at(g, size, RSI, 0);
        ext(g, 0xdec9);
        push_at(g, size, RDI, (1 - i) * size);
        push_at(g, size, RSI, size);
        ext(g, 0xdec9);
        ext(g, (i ? div : !div) ? 0xdee9 : 0xdec1);
        ext(g, 0xd8c9); /* fmul st, st(1) */
        pop_real(g, size, dst + i * size);
    }
    ext(g, 0xddd8);
}

static void mul_div(CG *g, bool div, int size, int dst, int a, int c) {
    int b = a + size;
    int d = c + size;
    int temp = dst + size; /* scratch until the final imaginary store */
    Jump zero = {0}, done = {0};
    if (size == 16)
        split_extended(g, a, temp);
    if (div) {
        dot(g, size, c, c, d, d, false, temp);
        if (size == 16)
            mov(g, RSI, RDX);
        ext(g, 0xd9e5); /* fxam */
        ext(g, 0xdfe0); /* fnstsw ax */
        alui(g, X_AND, RAX, 0x4500, false);
        alui(g, X_CMP, RAX, 0x4000, false);
        jcc(g, CC_E, &zero);
    }
    for (int i = 0; i < 2; i++) {
        dot(g, size, i ? b : a, c, i ? a : b, d, i ? div : !div, temp);
        if (div) {
            ext(g, 0xd8f1); /* fdiv st, st(1) keeping the denominator */
            if (size == 16)
                alu(g, X_SUB, RDX, RSI, false);
        }
        if (size == 16)
            scale(g, RDX, temp);
        pop_real(g, size, dst + i * size);
    }
    if (div)
        ext(g, 0xddd8); /* discard denominator */
    recover(g, div, size, dst, a, &done);
    if (div) {
        jmp(g, &done);
        bind_jump(g, &zero);
        ext(g, 0xddd8);
        /* Preserve the sign of the divisor's real zero. */
        for (int i = 0; i < 2; i++) {
            push_real(g, size, a + i * size);
            push_real(g, size, c);
            ext(g, 0xdef9); /* fdivp */
            pop_real(g, size, dst + i * size);
        }
    }
    bind_jump(g, &done);
}

void cx_binary(CG *g, NodeKind op, Type *ty, Node *rhs) {
    Type *real = ty->base;
    int size = (int)real->size;
    if (op == N_MUL || op == N_DIV) {
        int dst = pair_slot(g, ty);
        int left = -slot(g, 8 * size, real->align) + 4 * size;
        int right = left + 2 * size;
        copy_pair(g, ty, left);
        gen_expr(g, rhs);
        copy_pair(g, ty, right);
        mul_div(g, op == N_DIV, size, dst, left, right);
        g->used = -dst;
        lea(g, RAX, RBP, dst);
        return;
    }
    int left = snapshot(g, ty);
    gen_expr(g, rhs);
    if (op == N_EQ || op == N_NE) {
        mov(g, RDI, RAX);
        component(g, real, RDI, 0);
        fp_binary(g, op, real, -left);
        mov(g, RSI, RAX);
        component(g, real, RDI, size);
        fp_binary(g, op, real, -left - size);
        alu(g, op == N_EQ ? X_AND : X_OR, RAX, RSI, false);
        return;
    }
    if (size == 16) {
        for (int i = 0; i < 32; i += 16) {
            component(g, real, RAX, i);
            fp_binary(g, op, real, -left - i);
            gen_store(g, real, RBP, left + i);
        }
    } else {
        xmm_load(g, 0, RBP, left, size * 2);
        xmm_load(g, 1, RAX, 0, size * 2);
        if (size == 8)
            emit(g, 0x66);
        rr(g, op == N_ADD ? 0x0f58 : 0x0f5c, false, 0, 1); /* add/sub ps,pd */
        xmm_store(g, RBP, left, 0, size * 2);
    }
    g->used = -left;
    lea(g, RAX, RBP, left);
}
