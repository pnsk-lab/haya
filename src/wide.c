#include "x64.h"

/* Each 128-bit result lives in an aligned frame slot. Within an operation
   the accumulator is RDX:RAX, with RSI:RCX for a second operand. */
static void read_pair(CG *g, int base, int disp) {
    load(g, RDX, base, disp + 8, 8, true);
    load(g, RAX, base, disp, 8, true);
}

static void write_pair(CG *g, int dst) {
    store(g, RBP, -dst, RAX, 8);
    store(g, RBP, -dst + 8, RDX, 8);
}

static void result_address(CG *g, int dst) {
    if (g->live < dst)
        g->live = dst;
    g->used = g->live;
    lea(g, RAX, RBP, -dst);
}

static void literal_pair(CG *g, Node *n) {
    imm(g, RAX, n->val);
    imm(g, RDX, (int64_t)n->hi);
}

void wide_constant(CG *g, Node *n) {
    int dst = slot(g, 16, 16);
    literal_pair(g, n);
    write_pair(g, dst);
    result_address(g, dst);
}

void wide_unary(CG *g, NodeKind op) {
    int dst = slot(g, 16, 16);
    read_pair(g, RAX, 0);
    if (op == N_NEG) {
        rr(g, 0xf7, true, 3, RAX); /* neg, CF iff low word nonzero */
        alui(g, X_ADC, RDX, 0, true);
        rr(g, 0xf7, true, 3, RDX);
    } else {
        rr(g, 0xf7, true, 2, RAX); /* not */
        rr(g, 0xf7, true, 2, RDX);
    }
    write_pair(g, dst);
    result_address(g, dst);
}

/* Most integer literals fit a sign-extended imm32, particularly in the
   high word. For bit masks an entire half often needs no instruction. */
static void immediate_word(CG *g, int op, int dst, int src, int64_t k) {
    if ((!k && (op == X_OR || op == X_XOR)) || (k == -1 && op == X_AND))
        return;
    if (!k && op == X_AND) {
        alu(g, X_XOR, dst, dst, false);
    } else if (k == (int32_t)k) {
        alui(g, op, dst, (int32_t)k, true);
    } else {
        imm(g, src, k);
        alu(g, op, dst, src, true);
    }
}

static void alu_pair(CG *g, int lo, int hi, Node *rhs) {
    if (rhs->kind == N_INT) {
        immediate_word(g, lo, RAX, RCX, rhs->val);
        immediate_word(g, hi, RDX, RSI, (int64_t)rhs->hi);
    } else {
        alu(g, lo, RAX, RCX, true);
        alu(g, hi, RDX, RSI, true);
    }
}

static void compare_pair(CG *g, NodeKind op, bool uns, Node *rhs) {
    if (op == N_EQ || op == N_NE) {
        alu_pair(g, X_XOR, X_XOR, rhs);
        alu(g, X_OR, RAX, RDX, true);
        setcc(g, op == N_EQ ? CC_E : CC_NE, RAX);
        return;
    }
    /* SBB propagates the low-word borrow. Its final CF and SF^OF are
       valid for the entire subtraction, but ZF only covers the high word.
       Reverse the subtraction for > and <= to avoid depending on ZF. */
    if (op == N_GT || op == N_LE) {
        alu(g, X_CMP, RCX, RAX, true);
        alu(g, X_SBB, RSI, RDX, true);
    } else {
        alu(g, X_CMP, RAX, RCX, true);
        alu(g, X_SBB, RDX, RSI, true);
    }
    int cc = uns ? CC_B : CC_L;
    setcc(g, op == N_GE || op == N_LE ? cc ^ 1 : cc, RAX);
}

static void multiply_pair(CG *g) {
    /* The cross products contribute only their low 64 bits. Their sum
       and the full unsigned low-word product suffice modulo 2^128. */
    rr(g, 0x0faf, true, RSI, RAX);
    rr(g, 0x0faf, true, RDX, RCX);
    alu(g, X_ADD, RSI, RDX, true);
    rr(g, 0xf7, true, 4, RCX); /* mul rcx */
    alu(g, X_ADD, RDX, RSI, true);
}

/* Count -1 selects CL. SHLD/SHRD and a single-word shift handle the
   bottom six count bits. Bit 6 moves the result by one more word. */
static void shift_pair(CG *g, NodeKind op, bool uns, int count) {
    bool left = op == N_SHL;
    int src = left ? RAX : RDX;
    int dst = left ? RDX : RAX;
    int kind = left ? X_SHL : uns ? X_SHR : X_SAR;
    if (!count)
        return;
    if (count >= 64) {
        mov(g, dst, src);
        if (count != 64)
            shift(g, kind, dst, count - 64, true);
        if (kind == X_SAR)
            shift(g, X_SAR, src, 63, true);
        else
            alu(g, X_XOR, src, src, false);
        return;
    }
    if (left && count == 1) {
        alu(g, X_ADD, RAX, RAX, true);
        alu(g, X_ADC, RDX, RDX, true);
        return;
    }
    int opcode = left ? 0x0fa4 : 0x0fac;
    rr(g, count < 0 ? opcode + 1 : opcode, true, src, dst);
    if (count >= 0)
        emit(g, (unsigned)count);
    shift(g, kind, src, count, true);
    if (count < 0) {
        if (kind == X_SAR) {
            mov(g, RSI, src);
            shift(g, X_SAR, RSI, 63, true);
        } else {
            alu(g, X_XOR, RSI, RSI, false);
        }
        alui(g, X_AND, RCX, 64, false);
        rr(g, 0x0f45, true, dst, src); /* cmovne */
        rr(g, 0x0f45, true, src, RSI);
    }
}

/* A single set bit can lie in either word. Signed division still needs
   truncation toward zero, so only reduce unsigned division and remainder. */
static bool power_of_two(CG *g, NodeKind op, bool uns, Node *rhs) {
    if (op != N_MUL && !(uns && (op == N_DIV || op == N_MOD)))
        return false;
    uint64_t lo = (uint64_t)rhs->val, hi = rhs->hi;
    uint64_t bit = lo | hi;
    if (!bit || (lo && hi) || (bit & (bit - 1)))
        return false;
    if (op == N_MOD) {
        immediate_word(g, X_AND, RAX, RCX, (int64_t)(lo - 1));
        immediate_word(g, X_AND, RDX, RSI, hi ? (int64_t)(hi - 1) : 0);
    } else {
        int count = hi ? 64 : 0;
        for (; bit > 1; bit >>= 1)
            count++;
        shift_pair(g, op == N_MUL ? N_SHL : N_SHR, true, count);
    }
    return true;
}

void wide_binary(CG *g, NodeKind op, Type *ty, Node *rhs) {
    int mark = g->used;
    int dst = slot(g, 16, 16);
    read_pair(g, RAX, 0);
    if (rhs->kind == N_INT && power_of_two(g, op, ty->is_unsigned, rhs)) {
        write_pair(g, dst);
        result_address(g, dst);
        return;
    }
    if (op == N_DIV || op == N_MOD) {
        int left = slot(g, 16, 16);
        int right = slot(g, 16, 16);
        write_pair(g, left);
        if (rhs->kind == N_INT) {
            literal_pair(g, rhs);
        } else {
            gen_expr(g, rhs);
            read_pair(g, RAX, 0);
        }
        write_pair(g, right);
        wide_divide(g, op, ty, left, right, dst);
        result_address(g, dst);
        return;
    }

    bool shifting = op == N_SHL || op == N_SHR;
    int count = -1;
    if (rhs->kind == N_INT) {
        if (shifting) {
            count = (int)(rhs->val & 127);
        } else if (op == N_MUL || op >= N_LT) {
            imm(g, RCX, rhs->val);
            imm(g, RSI, (int64_t)rhs->hi);
        }
    } else {
        /* Preserve the value, including when evaluating rhs changes the
           object originally addressed by RAX or calls another function. */
        write_pair(g, dst);
        gen_expr(g, rhs);
        if (shifting && !int128(rhs->ty)) {
            mov(g, RCX, RAX);
        } else {
            load(g, RCX, RAX, 0, 8, true);
            if (!shifting || rhs->ty->is_volatile)
                load(g, RSI, RAX, 8, 8, true);
        }
        read_pair(g, RBP, -dst);
    }

    if (op >= N_EQ && op <= N_GE) {
        compare_pair(g, op, ty->is_unsigned, rhs);
        g->used = mark;
        return;
    }
    if (shifting) {
        shift_pair(g, op, ty->is_unsigned, count);
    } else if (op == N_MUL) {
        multiply_pair(g);
    } else {
        int lo, hi;
        switch (op) {
        case N_ADD: lo = X_ADD; hi = X_ADC; break;
        case N_SUB: lo = X_SUB; hi = X_SBB; break;
        case N_BITAND: lo = hi = X_AND; break;
        case N_BITOR: lo = hi = X_OR; break;
        case N_BITXOR: lo = hi = X_XOR; break;
        default: fatal("invalid 128-bit binary operation %d", op);
        }
        alu_pair(g, lo, hi, rhs);
    }
    write_pair(g, dst);
    result_address(g, dst);
}
