#include "x64.h"

/* Scalar float and double live in XMM0. Only long double uses the x87
   stack. It has exactly one entry for a live result and none otherwise. */

static void x87(CG *g, unsigned opcode) {
    emit(g, opcode >> 8);
    emit(g, opcode & 255);
}

static void sse(CG *g, Type *ty, int opcode, bool wide, int dst, int src) {
    emit(g, ty->kind == TY_FLOAT ? 0xf3 : 0xf2);
    rr(g, opcode, wide, dst, src);
}

static void xmm_bits(CG *g, int dst, bool wide, uint64_t bits) {
    if (!bits) {
        rr(g, 0x0f57, false, dst, dst); /* xorps */
        return;
    }
    imm(g, RAX, (int64_t)bits);
    emit(g, 0x66);
    rr(g, 0x0f6e, wide, dst, RAX); /* movd / movq */
}

void fp_constant(CG *g, Node *n) {
    if (n->ty->kind == TY_FLOAT) {
        float x = (float)n->fval;
        uint32_t b;
        memcpy(&b, &x, 4);
        xmm_bits(g, 0, false, b);
    } else if (n->ty->kind == TY_DOUBLE) {
        double x = (double)n->fval;
        uint64_t b;
        memcpy(&b, &x, 8);
        xmm_bits(g, 0, true, b);
    } else {
        uint64_t mantissa;
        uint16_t exponent;
        memcpy(&mantissa, &n->fval, 8);
        memcpy(&exponent, (unsigned char *)&n->fval + 8, 2);
        if ((!mantissa && !(exponent & 0x7fff)) ||
            (mantissa == (1ULL << 63) && (exponent & 0x7fff) == 0x3fff)) {
            x87(g, mantissa ? 0xd9e8 : 0xd9ee); /* fld1 / fldz */
            if (exponent & 0x8000)
                x87(g, 0xd9e0); /* fchs */
            return;
        }
        int mark = g->used;
        int d = -slot(g, 16, 16);
        imm(g, RAX, (int64_t)mantissa);
        store(g, RBP, d, RAX, 8);
        imm(g, RAX, exponent);
        store(g, RBP, d + 8, RAX, 2);
        rm(g, 0xdb, false, 5, RBP, d); /* fld tbyte */
        g->used = mark;
    }
}

void fp_neg(CG *g, Type *ty) {
    if (ty->kind == TY_LDOUBLE) {
        x87(g, 0xd9e0); /* fchs */
        return;
    }
    bool wide = ty->kind == TY_DOUBLE;
    xmm_bits(g, 1, wide, 1ULL << (wide ? 63 : 31));
    rr(g, 0x0f57, false, 0, 1); /* xorps */
}

/* Both ucomis and fucomip set ZF, PF and CF on unordered comparisons.
   Compare b against a for a < b or a <= b, so that seta/setae always
   reject unordered pairs. For equality also check the parity flag. */
static void compare_result(CG *g, NodeKind op) {
    if (op == N_EQ || op == N_NE) {
        setcc(g, op == N_EQ ? CC_E : CC_NE, RAX);
        setcc(g, op == N_EQ ? CC_NP : CC_P, RCX);
        alu(g, op == N_EQ ? X_AND : X_OR, RAX, RCX, false);
    } else {
        setcc(g, op == N_GT || op == N_LT ? CC_A : CC_AE, RAX);
    }
}

static void compare_pop(CG *g) {
    x87(g, 0xdfe9); /* fucomip st, st(1) */
    x87(g, 0xddd8); /* fstp st(0) */
}

static void to_bool(CG *g, Type *from) {
    if (from->kind == TY_LDOUBLE) {
        x87(g, 0xd9ee); /* fldz */
        compare_pop(g);
    } else {
        xmm_bits(g, 1, false, 0);
        if (from->kind == TY_DOUBLE)
            emit(g, 0x66);
        rr(g, 0x0f2e, false, 0, 1); /* ucomiss / ucomisd */
    }
    compare_result(g, N_NE);
}

void fp_binary(CG *g, NodeKind op, Type *ty, int left) {
    if (ty->kind == TY_LDOUBLE) {
        rm(g, 0xdb, false, 5, RBP, -left); /* st(0) = lhs, st(1) = rhs */
        switch (op) {
        case N_ADD: x87(g, 0xdec1); return; /* faddp */
        case N_SUB: x87(g, 0xdee1); return; /* fsubrp */
        case N_MUL: x87(g, 0xdec9); return; /* fmulp */
        case N_DIV: x87(g, 0xdef1); return; /* fdivrp */
        default:
            if (op == N_LT || op == N_LE)
                x87(g, 0xd9c9); /* fxch */
            compare_pop(g);
            compare_result(g, op);
            return;
        }
    }

    bool wide = ty->kind == TY_DOUBLE;
    if (op == N_ADD || op == N_MUL) {
        emit(g, wide ? 0xf2 : 0xf3);
        rm(g, op == N_ADD ? 0x0f58 : 0x0f59, false, 0, RBP, -left);
    } else if (op == N_SUB || op == N_DIV) {
        rr(g, 0x0f28, false, 1, 0); /* movaps */
        xmm_load(g, 0, RBP, -left, wide ? 8 : 4);
        sse(g, ty, op == N_SUB ? 0x0f5c : 0x0f5e, false, 0, 1);
    } else {
        if (op == N_GT || op == N_GE) {
            xmm_load(g, 1, RBP, -left, wide ? 8 : 4);
            if (wide)
                emit(g, 0x66);
            rr(g, 0x0f2e, false, 1, 0);
        } else {
            if (wide)
                emit(g, 0x66);
            rm(g, 0x0f2e, false, 0, RBP, -left);
        }
        compare_result(g, op);
    }
}

static bool unsigned64(Type *ty) {
    return ty->size == 8 && ty->is_unsigned;
}

static void int_to_sse(CG *g, Type *from, Type *to) {
    xmm_bits(g, 0, false, 0);
    if (!unsigned64(from)) {
        bool wide = from->size == 8 || (from->size == 4 && from->is_unsigned);
        sse(g, to, 0x0f2a, wide, 0, RAX); /* cvtsi2ss / cvtsi2sd */
        return;
    }
    Jump high = {0}, done = {0};
    test_reg(g, RAX, true);
    jcc(g, CC_S, &high);
    sse(g, to, 0x0f2a, true, 0, RAX);
    jmp(g, &done);
    bind_jump(g, &high);
    /* Halve with a sticky low bit before rounding. Doubling the converted
       result is then exact, even for integers one unit past a midpoint. */
    mov(g, RCX, RAX);
    alui(g, X_AND, RCX, 1, false);
    shift(g, X_SHR, RAX, 1, true);
    alu(g, X_OR, RAX, RCX, true);
    sse(g, to, 0x0f2a, true, 0, RAX);
    sse(g, to, 0x0f58, false, 0, 0);
    bind_jump(g, &done);
}

static void int_to_x87(CG *g, Type *from) {
    int d = -slot(g, 16, 16);
    store(g, RBP, d, RAX, 8);
    rm(g, 0xdf, false, 5, RBP, d); /* fild qword */
    if (unsigned64(from)) {
        Jump done = {0};
        test_reg(g, RAX, true);
        jcc(g, CC_NS, &done);
        /* The signed load interpreted bit 63 as negative. Add 2^64,
           exactly representable as a single-precision memory operand. */
        rm(g, 0xc7, false, 0, RBP, d + 8);
        emit32(g, 0x5f800000);
        rm(g, 0xd8, false, 0, RBP, d + 8); /* fadd dword */
        bind_jump(g, &done);
    }
}

static void sse_to_int(CG *g, Type *from, Type *to) {
    if (!unsigned64(to)) {
        bool wide = to->size == 8 || (to->size == 4 && to->is_unsigned);
        sse(g, from, 0x0f2c, wide, RAX, 0); /* cvttss2si / cvttsd2si */
        return;
    }
    bool wide = from->kind == TY_DOUBLE;
    Jump low = {0}, done = {0};
    xmm_bits(g, 1, wide, wide ? 0x43e0000000000000ULL : 0x5f000000); /* 2^63 */
    if (wide)
        emit(g, 0x66);
    rr(g, 0x0f2e, false, 0, 1);
    jcc(g, CC_B, &low);
    sse(g, from, 0x0f5c, false, 0, 1); /* subtract 2^63 */
    sse(g, from, 0x0f2c, true, RAX, 0);
    rr(g, 0x0fba, true, 5, RAX); /* bts rax, 63 */
    emit(g, 63);
    jmp(g, &done);
    bind_jump(g, &low);
    sse(g, from, 0x0f2c, true, RAX, 0);
    bind_jump(g, &done);
}

static void x87_to_int(CG *g, Type *to) {
    int d = -slot(g, 16, 16);
    /* C requires truncation. Save and restore the control word around
       fistp to support the base x86-64 ISA without SSE3's fisttp. */
    rm(g, 0xd9, false, 7, RBP, d); /* fnstcw */
    load(g, RAX, RBP, d, 2, true);
    alui(g, X_OR, RAX, 0xc00, false);
    store(g, RBP, d + 2, RAX, 2);
    if (unsigned64(to)) {
        Jump low = {0};
        rm(g, 0xc7, false, 0, RBP, d + 4);
        emit32(g, 0x5f000000); /* 2^63 */
        imm(g, RCX, 0);
        rm(g, 0xd9, false, 0, RBP, d + 4); /* fld dword */
        x87(g, 0xdfe9); /* fucomip: 2^63 > x? */
        jcc(g, CC_A, &low);
        rm(g, 0xd8, false, 4, RBP, d + 4); /* fsub dword */
        imm(g, RCX, INT64_MIN);
        bind_jump(g, &low);
    }
    rm(g, 0xd9, false, 5, RBP, d + 2); /* fldcw */
    rm(g, 0xdf, false, 7, RBP, d + 8); /* fistp qword */
    rm(g, 0xd9, false, 5, RBP, d);
    load(g, RAX, RBP, d + 8, 8, false);
    if (unsigned64(to))
        alu(g, X_OR, RAX, RCX, true);
}

void fp_cast(CG *g, Type *from, Type *to) {
    if (from->kind == to->kind)
        return;
    int mark = g->used;
    if (to->kind == TY_VOID) {
        if (from->kind == TY_LDOUBLE)
            x87(g, 0xddd8); /* fstp st(0) */
    } else if (to->kind == TY_BOOL) {
        to_bool(g, from);
    } else if (!floating(from)) {
        if (to->kind == TY_LDOUBLE)
            int_to_x87(g, from);
        else
            int_to_sse(g, from, to);
    } else if (!floating(to)) {
        if (from->kind == TY_LDOUBLE)
            x87_to_int(g, to);
        else
            sse_to_int(g, from, to);
        normalize(g, to);
    } else if (to->kind == TY_LDOUBLE) {
        int d = -slot(g, 8, 8);
        bool wide = from->kind == TY_DOUBLE;
        xmm_store(g, RBP, d, 0, wide ? 8 : 4);
        rm(g, wide ? 0xdd : 0xd9, false, 0, RBP, d); /* fld */
    } else if (from->kind == TY_LDOUBLE) {
        int d = -slot(g, 8, 8);
        bool wide = to->kind == TY_DOUBLE;
        rm(g, wide ? 0xdd : 0xd9, false, 3, RBP, d); /* fstp */
        xmm_load(g, 0, RBP, d, wide ? 8 : 4);
    } else {
        sse(g, from, 0x0f5a, false, 0, 0); /* cvtss2sd / cvtsd2ss */
    }
    g->used = mark;
}

static void classify_x87(CG *g, Builtin op) {
    /* FXAM classifies the value in C3:C2:C0. C1 holds the sign bit. */
    x87(g, 0xd9e5); /* fxam */
    x87(g, 0xdfe0); /* fnstsw ax */
    x87(g, 0xddd8); /* fstp st(0) */
    if (op == BI_SIGNBIT) {
        shift(g, X_SHR, RAX, 9, false);
        alui(g, X_AND, RAX, 1, false);
    } else if (op == BI_ISFINITE) {
        alui(g, X_AND, RAX, 0x100, false);
        setcc(g, CC_E, RAX);
    } else {
        alui(g, X_AND, RAX, 0x4500, false);
        alui(g, X_CMP, RAX, op == BI_ISNAN ? 0x100 : 0x500, false);
        setcc(g, CC_E, RAX);
    }
}

static void classify_sse(CG *g, Builtin op, bool wide) {
    emit(g, 0x66);
    rr(g, 0x0f7e, wide, 0, RAX); /* movd / movq */
    if (op == BI_SIGNBIT) {
        shift(g, X_SHR, RAX, wide ? 63 : 31, wide);
        return;
    }
    /* After shifting the sign bit out, finite, infinite and NaN encodings
       sort in that order as unsigned integers. */
    shift(g, X_SHL, RAX, 1, wide);
    if (wide) {
        imm(g, RCX, (int64_t)0xffe0000000000000ULL);
        alu(g, X_CMP, RAX, RCX, true);
    } else {
        alui(g, X_CMP, RAX, (int32_t)0xff000000u, false);
    }
    setcc(g, op == BI_ISNAN ? CC_A : op == BI_ISINF ? CC_E : CC_B, RAX);
}

void fp_builtin(CG *g, Node *n) {
    gen_expr(g, n->lhs);
    Type *ty = n->lhs->ty;
    if (ty->kind == TY_LDOUBLE) {
        if (n->builtin == BI_FABS)
            x87(g, 0xd9e1);
        else if (n->builtin == BI_SQRT)
            x87(g, 0xd9fa);
        else
            classify_x87(g, n->builtin);
        return;
    }
    bool wide = ty->kind == TY_DOUBLE;
    if (n->builtin == BI_FABS) {
        xmm_bits(g, 1, wide, (1ULL << (wide ? 63 : 31)) - 1);
        rr(g, 0x0f54, false, 0, 1); /* andps */
    } else if (n->builtin == BI_SQRT) {
        sse(g, ty, 0x0f51, false, 0, 0);
    } else {
        classify_sse(g, n->builtin, wide);
    }
}
