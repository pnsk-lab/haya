#include "x64.h"

/* Apply the sign mask in RSI to the magnitude in RDX:RAX, or vice versa.
   The operations work even for -2^127, whose magnitude is unsigned. */
static void apply_sign(CG *g) {
    alu(g, X_XOR, RAX, RSI, true);
    alu(g, X_XOR, RDX, RSI, true);
    alu(g, X_SUB, RAX, RSI, true);
    alu(g, X_SBB, RDX, RSI, true);
}

static void wide_to_sse(CG *g, bool uns, bool dbl) {
    int bias = dbl ? 1023 : 127;
    Jump top = {0}, done = {0};
    load(g, RDX, RAX, 8, 8, true);
    load(g, RAX, RAX, 0, 8, true);
    if (!uns) {
        mov(g, RSI, RDX);
        shift(g, X_SAR, RSI, 63, true);
        apply_sign(g);
    }

    /* Normalize the magnitude to put its leading one at bit 127. The
       exponent in EDI accounts for the 65 bits discarded below. */
    rr(g, 0x0f57, false, 0, 0); /* xorps xmm0,xmm0 */
    imm(g, RDI, bias + 65);
    rr(g, 0x0fbd, true, RCX, RDX); /* bsr */
    jcc(g, CC_NE, &top);
    rr(g, 0x0fbd, true, RCX, RAX);
    jcc(g, CC_E, &done); /* zero */
    mov(g, RDX, RAX);
    alu(g, X_XOR, RAX, RAX, false);
    alui(g, X_SUB, RDI, 64, false);
    bind_jump(g, &top);
    alui(g, X_XOR, RCX, 63, false);
    rr(g, 0x0fa5, true, RAX, RDX); /* shld rdx,rax,cl */
    shift(g, X_SHL, RAX, -1, true);
    alu(g, X_SUB, RDI, RCX, false);
    shift(g, X_SHL, RDI, dbl ? 52 : 23, dbl);
    emit(g, 0x66);
    rr(g, 0x0f6e, dbl, 1, RDI); /* xmm1 = 2^exponent */

    /* Keep 63 bits, jamming the discarded bits into the last one.
       This preserves ties and the direction of every inexact result.
       Round once at the destination precision, then rescale exactly
       (except for possible binary32 overflow). */
    rr(g, 0xf7, true, 3, RAX); /* neg, CF iff low word nonzero */
    alu(g, X_SBB, RAX, RAX, false);
    alu(g, X_OR, RAX, RDX, false);
    alui(g, X_AND, RAX, 1, false);
    shift(g, X_SHR, RDX, 1, true);
    alu(g, X_OR, RAX, RDX, true);
    if (!uns) {
        alu(g, X_XOR, RAX, RSI, true);
        alu(g, X_SUB, RAX, RSI, true);
    }
    emit(g, dbl ? 0xf2 : 0xf3);
    rr(g, 0x0f2a, true, 0, RAX); /* cvtsi2sd / cvtsi2ss */
    emit(g, dbl ? 0xf2 : 0xf3);
    rr(g, 0x0f59, false, 0, 1); /* mulsd / mulss */
    bind_jump(g, &done);
}

/* Convert an unsigned word exactly. FILD treats it as signed, so add
   either 2^64 or zero according to the sign bit, without branching. */
static void push_word(CG *g, int off, int d) {
    load(g, RDX, RAX, off, 8, true);
    store(g, RBP, d, RDX, 8);
    rm(g, 0xdf, false, 5, RBP, d); /* fildq */
    shift(g, X_SAR, RDX, 63, true);
    alui(g, X_AND, RDX, 0x5f800000, false);
    store(g, RBP, d + 8, RDX, 4);
    rm(g, 0xd8, false, 0, RBP, d + 8); /* fadds */
}

static void wide_to_extended(CG *g, bool uns) {
    /* Extended precision can represent each 64-bit word exactly. Only
       the final addition rounds, even when the high word is negative. */
    int mark = g->used;
    int d = -slot(g, 16, 8);
    if (uns)
        push_word(g, 8, d);
    else
        rm(g, 0xdf, false, 5, RAX, 8); /* fildq */
    rm(g, 0xc7, false, 0, RBP, d + 12);
    emit32(g, 0x5f800000); /* 2^64 */
    rm(g, 0xd8, false, 1, RBP, d + 12); /* fmuls */
    push_word(g, 0, d);
    emit(g, 0xde);
    emit(g, 0xc1); /* faddp */
    g->used = mark;
}

/* Split a real input into a left-aligned significand in RAX, its
   exponent in ECX and optionally a sign mask in RSI. Shifting the
   significand truncates toward zero independently of the FP environment.
   Values outside the destination range have undefined behavior in C. */
static void real_to_wide(CG *g, Type *from, bool uns, int d) {
    int bits;
    if (from->kind == TY_LDOUBLE) {
        bits = 15;
        rm(g, 0xdb, false, 7, RBP, d); /* fstpt */
        load(g, RAX, RBP, d, 8, true);
        load(g, RCX, RBP, d + 8, 2, true);
    } else {
        bool dbl = from->kind == TY_DOUBLE;
        bits = dbl ? 11 : 8;
        int frac = dbl ? 52 : 23;
        emit(g, 0x66);
        rr(g, 0x0f7e, dbl, 0, RAX); /* movq / movd */
        mov(g, RCX, RAX);
        shift(g, X_SHR, RCX, frac, dbl);
        shift(g, X_SHL, RAX, 63 - frac, true);
        rr(g, 0x0fba, true, 5, RAX); /* bts rax,63: implicit one */
        emit(g, 63);
    }
    if (!uns) {
        mov(g, RSI, RCX);
        shift(g, X_SHR, RSI, bits, false);
        rr(g, 0xf7, true, 3, RSI); /* neg */
    }

    Jump left = {0}, pair = {0}, done = {0};
    alu(g, X_XOR, RDX, RDX, false);
    alui(g, X_AND, RCX, (1 << bits) - 1, false);
    int bias = (1 << (bits - 1)) - 1;
    alui(g, X_SUB, RCX, bias + 63, false);
    jcc(g, CC_GE, &left);
    rr(g, 0xf7, false, 3, RCX); /* neg */
    alui(g, X_CMP, RCX, 64, false);
    rr(g, 0x0f43, true, RAX, RDX); /* cmovae: |x| < 1, including subnormals */
    shift(g, X_SHR, RAX, -1, true);
    jmp(g, &done);

    bind_jump(g, &left);
    alui(g, X_CMP, RCX, 64, false);
    jcc(g, CC_B, &pair);
    mov(g, RDX, RAX); /* 2^127 <= |x| < 2^128 */
    alu(g, X_XOR, RAX, RAX, false);
    bind_jump(g, &pair);
    rr(g, 0x0fa5, true, RAX, RDX); /* shld rdx,rax,cl */
    shift(g, X_SHL, RAX, -1, true);
    bind_jump(g, &done);
    if (!uns)
        apply_sign(g);
}

void wide_cast(CG *g, Type *from, Type *to) {
    if (to->kind == TY_VOID || (int128(from) && int128(to)))
        return;
    if (int128(from)) {
        if (to->kind == TY_BOOL) {
            load(g, RDX, RAX, 8, 8, true);
            rm(g, 0x0b, true, RDX, RAX, 0); /* or rdx,[rax] */
            setcc(g, CC_NE, RAX);
        } else if (floating(to) || is_complex(to)) {
            Type *real = is_complex(to) ? to->base : to;
            if (real->kind == TY_LDOUBLE)
                wide_to_extended(g, from->is_unsigned);
            else
                wide_to_sse(g, from->is_unsigned, real->kind == TY_DOUBLE);
            if (is_complex(to))
                cx_cast(g, real, to);
        } else {
            load(g, RAX, RAX, 0, (int)to->size, to->is_unsigned);
        }
        return;
    }

    int dest = slot(g, 16, 16);
    g->live = dest;
    if (is_complex(from)) {
        cx_cast(g, from, from->base);
        from = from->base;
    }
    if (floating(from)) {
        real_to_wide(g, from, to->is_unsigned, -dest);
    } else if (from->is_unsigned && from->kind != TY_PTR) {
        alu(g, X_XOR, RDX, RDX, false);
    } else {
        /* A direct pointer cast goes through intptr_t on GNU x86-64. */
        emit(g, 0x48);
        emit(g, 0x99); /* cqo */
    }
    store(g, RBP, -dest, RAX, 8);
    store(g, RBP, 8 - dest, RDX, 8);
    lea(g, RAX, RBP, -dest);
}
