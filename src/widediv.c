#include "x64.h"

/* Conditionally negate hi:lo using the sign bit of RCX. This also works
   when taking the unsigned magnitude of the most negative signed input. */
static void apply_sign(CG *g, int hi, int lo) {
    shift(g, X_SAR, RCX, 63, true);
    alu(g, X_XOR, lo, RCX, true);
    alu(g, X_XOR, hi, RCX, true);
    alu(g, X_SUB, lo, RCX, true);
    alu(g, X_SBB, hi, RCX, true);
}

/* Dividend A = RDX:RAX, divisor B = RDI:RSI. With B.hi == 0, one DIV
   suffices when A.hi < B. Otherwise divide the high word first to leave
   a remainder small enough for the low-word DIV. */
static void small_divisor(CG *g, bool rem) {
    Jump low = {0};
    alu(g, X_CMP, RDX, RSI, true);
    jcc(g, CC_B, &low);
    mov(g, RCX, RAX);
    mov(g, RAX, RDX);
    alu(g, X_XOR, RDX, RDX, false);
    rr(g, 0xf7, true, 6, RSI); /* div rsi */
    if (!rem)
        mov(g, RDI, RAX);
    mov(g, RAX, RCX);
    bind_jump(g, &low);
    rr(g, 0xf7, true, 6, RSI);
    if (rem)
        mov(g, RAX, RDX);
    mov(g, RDX, RDI); /* high quotient, or zero */
}

/* When B.hi != 0 the quotient fits in one word. Keep the top 64 bits D
   of B, discarding k = bit_length(B.hi) low bits. The trial quotient
   q = floor(A / (D << k)) never underestimates. Its excess product
   q*B - A is at most q * (B mod 2^k), which is less than B:
     k == 1: q * (B mod 2) <= q < 2^64 <= B
     k >= 2: q * 2^k <= A / D < 2^65 <= B
   Thus at most one correction is needed. */
static void large_divisor(CG *g, bool rem, int saved, bool save) {
    Jump done = {0};
    if (!rem)
        alu(g, X_XOR, R8, R8, false);
    alu(g, X_CMP, RDX, RDI, true);
    jcc(g, CC_B, &done); /* A < B */
    if (save) {
        store(g, RBP, -saved, RAX, 8);
        store(g, RBP, 8 - saved, RDX, 8);
    }

    /* DIV of A >> 1 by D cannot overflow. Shift the quotient by k-1
       more bits. Both shift counts are in [0, 63], even for k == 64. */
    rr(g, 0x0fbd, true, RCX, RDI); /* bsr, k-1 */
    mov(g, R8, RDI);
    rr(g, 0xf7, false, 2, RCX);    /* not ecx, CL mod 64 = 64-k */
    rr(g, 0x0fa5, true, RSI, R8);  /* shld r8, rsi, cl */
    rr(g, 0x0fac, true, RDX, RAX); /* shrd rax, rdx, 1 */
    emit(g, 1);
    shift(g, X_SHR, RDX, 1, true);
    rr(g, 0xf7, true, 6, R8);
    rr(g, 0xf7, false, 2, RCX);
    shift(g, X_SHR, RAX, -1, true);

    /* q*B can exceed 128 bits. Subtract q*B.hi from A.hi first, which
       cannot borrow since B.hi << 64 <= D << k. The final subtraction
       of q*B.lo then sets CF exactly when q is one too large. */
    int hi = rem ? R8 : RDI;
    int lo = rem ? R8 : RSI;
    mov(g, R8, rem ? RDI : RAX); /* keep divisor or trial quotient */
    rr(g, 0x0faf, true, hi, RAX);
    load(g, RCX, RBP, 8 - saved, 8, true);
    alu(g, X_SUB, RCX, hi, true);
    rr(g, 0xf7, true, 4, RSI); /* mul rsi */
    load(g, lo, RBP, -saved, 8, true);
    alu(g, X_SUB, lo, RAX, true);
    alu(g, X_SBB, RCX, RDX, true);
    if (rem) {
        mov(g, RAX, lo);
        mov(g, RDX, RCX);
        jcc(g, CC_AE, &done);
        alu(g, X_ADD, RAX, RSI, true);
        alu(g, X_ADC, RDX, RDI, true);
        bind_jump(g, &done);
    } else {
        alui(g, X_SBB, R8, 0, true);
        bind_jump(g, &done);
        mov(g, RAX, R8);
        alu(g, X_XOR, RDX, RDX, false);
    }
}

/* All three slots are distinct. Signed division uses dest as a scratch
   copy of |A|, retaining the original input signs for the final step. */
void wide_divide(CG *g, NodeKind op, Type *ty, int left, int right, int dest) {
    bool rem = op == N_MOD;
    bool uns = ty->is_unsigned;
    load(g, RAX, RBP, -left, 8, true);
    load(g, RDX, RBP, 8 - left, 8, true);
    load(g, RSI, RBP, -right, 8, true);
    load(g, RDI, RBP, 8 - right, 8, true);
    if (!uns) {
        mov(g, RCX, RDX);
        apply_sign(g, RDX, RAX);
        mov(g, RCX, RDI);
        apply_sign(g, RDI, RSI);
    }

    Jump large = {0}, finish = {0};
    test_reg(g, RDI, true);
    jcc(g, CC_NE, &large);
    small_divisor(g, rem);
    jmp(g, &finish);
    bind_jump(g, &large);
    large_divisor(g, rem, uns ? left : dest, !uns);
    bind_jump(g, &finish);

    if (!uns) {
        load(g, RCX, RBP, 8 - left, 8, true);
        if (!rem)
            rm(g, 0x33, true, RCX, RBP, 8 - right); /* xor signs */
        apply_sign(g, RDX, RAX);
    }
    store(g, RBP, -dest, RAX, 8);
    store(g, RBP, 8 - dest, RDX, 8);
}
