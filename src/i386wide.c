#include "i386.h"

/* EDX:EAX holds the accumulator. Keep the other 64-bit value in two
   directly addressable words whenever possible, including across calls. */
typedef struct {
    const char *lo, *hi;
} Words;

static Words immediate(uint64_t k) {
    return (Words){format("$%d", (int32_t)k), format("$%d", (int32_t)(k >> 32))};
}

static Words direct(Node *n) {
    if (n->kind == N_INT)
        return immediate((uint64_t)n->val);
    while (n->kind == N_CAST && n->ty->size == 8 && integer(n->lhs->ty) &&
           (n->lhs->ty->size == 8 || (n->lhs->ty->size == 4 && n->lhs->ty->is_unsigned)))
        n = n->lhs;
    if (!n->ty->is_volatile && !n->ty->is_atomic) {
        const char *lo = i_memory(n, 0);
        if (lo)
            return (Words){lo, n->ty->size == 4 ? "$0" : i_memory(n, 4)};
    }
    return (Words){0};
}

static Words save_pair(I386 *g) {
    int disp = i_slot(g, 8, 4);
    Words a = {i_frame(disp), i_frame(disp + 4)};
    i_emit(g, "\tmovl %%eax, %s\n\tmovl %%edx, %s\n", a.lo, a.hi);
    return a;
}

static void restore_pair(I386 *g, Words a) {
    i_emit(g, "\tmovl %s, %%eax\n\tmovl %s, %%edx\n", a.lo, a.hi);
}

static void bit_op(I386 *g, NodeKind op, const char *src, const char *dst) {
    if (!strcmp(src, "$0")) {
        if (op == N_BITAND)
            i_emit(g, "\txorl %s, %s\n", dst, dst);
        return;
    }
    if (!strcmp(src, "$-1") && op != N_BITOR) {
        if (op == N_BITXOR)
            i_emit(g, "\tnotl %s\n", dst);
        return;
    }
    const char *name = op == N_BITAND ? "and" : op == N_BITOR ? "or" : "xor";
    i_emit(g, "\t%sl %s, %s\n", name, src, dst);
}

static void compare(I386 *g, NodeKind op, bool uns, Words b) {
    const char *cc;
    if (op == N_EQ || op == N_NE) {
        bit_op(g, N_BITXOR, b.lo, "%eax");
        bit_op(g, N_BITXOR, b.hi, "%edx");
        i_emit(g, "\torl %%edx, %%eax\n");
        cc = op == N_EQ ? "e" : "ne";
    } else {
        /* Propagate the borrow. After SBB only CF and SF^OF describe
           the full result, so implement > and <= by reversing operands. */
        if (op == N_GT || op == N_LE)
            i_emit(g, "\tcmpl %%eax, %s\n\tmovl %s, %%ecx\n\tsbbl %%edx, %%ecx\n", b.lo, b.hi);
        else
            i_emit(g, "\tcmpl %s, %%eax\n\tsbbl %s, %%edx\n", b.lo, b.hi);
        bool less = op == N_LT || op == N_GT;
        cc = uns ? (less ? "b" : "ae") : (less ? "l" : "ge");
    }
    i_emit(g, "\tset%s %%al\n\tmovzbl %%al, %%eax\n", cc);
}

/* A 32-bit shift instruction masks the count to five bits. The sixth
   bit selects a whole-word move, either alone or after the two shifts. */
static void shift_pair(I386 *g, bool left, bool uns, int count) {
    if (!count)
        return;
    bool sign = !left && !uns;
    const char *name = left ? "shl" : sign ? "sar" : "shr";
    const char *src = left ? "%eax" : "%edx";
    const char *dst = left ? "%edx" : "%eax";
    if (count == 1) {
        if (left)
            i_emit(g, "\taddl %%eax, %%eax\n\tadcl %%edx, %%edx\n");
        else
            i_emit(g, "\t%sl $1, %%edx\n\trcrl $1, %%eax\n", name);
        return;
    }
    if (count < 32) {
        const char *amount = count < 0 ? "%cl" : format("$%d", count);
        i_emit(g, "\t%s %s, %s, %s\n\t%sl %s, %s\n",
               left ? "shldl" : "shrdl", amount, src, dst, name, amount, src);
        if (count >= 0)
            return;
    }
    const char *done = NULL;
    if (count < 0) {
        done = i_new_label(g);
        i_emit(g, "\ttestb $32, %%cl\n\tjz %s\n", done);
    }
    i_emit(g, "\txchgl %%eax, %%edx\n");
    if (count > 32)
        i_emit(g, "\t%sl $%d, %s\n", name, count - 32, dst);
    if (sign)
        i_emit(g, "\tcltd\n");
    else
        i_emit(g, "\txorl %s, %s\n", src, src);
    if (done)
        i_emit(g, "%s:\n", done);
}

/* Cross terms contribute only to the high word. MUL supplies both
   halves of the unsigned low-word product, even for signed operands. */
static void multiply(I386 *g, Words b) {
    if (!strcmp(b.lo, "$0")) {
        i_emit(g, "\timull %s, %%eax, %%edx\n\txorl %%eax, %%eax\n", b.hi);
        return;
    }
    if (!strcmp(b.hi, "$0")) {
        if (b.lo[0] == '$')
            i_emit(g, "\timull %s, %%edx, %%ecx\n", b.lo);
        else
            i_emit(g, "\tmovl %%edx, %%ecx\n\timull %s, %%ecx\n", b.lo);
    } else {
        i_emit(g, "\tmovl %s, %%ecx\n\timull %%eax, %%ecx\n"
                  "\timull %s, %%edx\n\taddl %%edx, %%ecx\n", b.hi, b.lo);
    }
    if (b.lo[0] == '$') {
        i_emit(g, "\tmovl %s, %%edx\n", b.lo);
        b.lo = "%edx";
    }
    i_emit(g, "\tmull %s\n\taddl %%ecx, %%edx\n", b.lo);
}

/* A signed negative factor represents its unsigned bit pattern minus
   2^64. Subtract the other factor from the top half of the product. */
static void signed_factor(I386 *g, Words x, Words y) {
    const char *skip = i_new_label(g);
    i_emit(g, "\tcmpl $0, %s\n\tjns %s\n\tsubl %s, %%esi\n\tsbbl %s, %%edi\n%s:\n",
           x.hi, skip, y.lo, y.hi, skip);
}

/* Compute the full 128-bit product, including carries on both shifted
   cross terms. EDI:ESI:EBX:ECX holds the four words between MULs. */
static void full_product(I386 *g, Words a, Words b, bool ua, bool ub) {
    g->saves |= I_BX | I_SI | I_DI;
    i_emit(g, "\tmovl %s, %%eax\n\tmull %s\n\tmovl %%eax, %%esi\n\tmovl %%edx, %%edi\n",
           a.hi, b.hi);
    i_emit(g, "\tmovl %s, %%eax\n\tmull %s\n\tmovl %%eax, %%ecx\n\tmovl %%edx, %%ebx\n",
           a.lo, b.lo);
    for (int i = 0; i < 2; i++)
        i_emit(g, "\tmovl %s, %%eax\n\tmull %s\n\taddl %%eax, %%ebx\n"
                  "\tadcl %%edx, %%esi\n\tadcl $0, %%edi\n",
               i ? a.hi : a.lo, i ? b.lo : b.hi);
    if (!ua) signed_factor(g, a, b);
    if (!ub) signed_factor(g, b, a);
    i_emit(g, "\tmovl %%ecx, %%eax\n\tmovl %%ebx, %%edx\n");
}

static bool fits64(Node *x, bool uns) {
    return x->ty->is_unsigned == uns || (!uns && x->ty->size < 8) ||
           (x->kind == N_INT && x->val >= 0);
}

/* Fold discarded words into ESI. Each discarded bit must be zero or a
   copy of the retained sign bit, including for bit-field predicates. */
static void check_width(I386 *g, int bits, bool uns, bool product) {
    const char *last = bits <= 32 ? "%eax" : "%edx";
    if (!uns) {
        i_emit(g, "\tmovl %s, %%ecx\n\tsarl $31, %%ecx\n\txorl %%ecx, %%esi\n", last);
        if (product) i_emit(g, "\txorl %%ecx, %%edi\n");
        if (bits <= 32) i_emit(g, "\txorl %%ecx, %%edx\n");
    }
    if (product) i_emit(g, "\torl %%edi, %%esi\n");
    if (bits <= 32) i_emit(g, "\torl %%edx, %%esi\n");
    if (bits % 32) {
        int count = bits % 32 - !uns;
        if (count) i_emit(g, "\t%s $%d, %s\n", uns ? "shrl" : "sarl", count, last);
        if (!uns) i_emit(g, "\txorl %%ecx, %s\n", last);
        i_emit(g, "\torl %s, %%esi\n", last);
    }
    i_emit(g, "\ttestl %%esi, %%esi\n");
}

void i_checked_wide(I386 *g, Node *n, Type *out, int bits, const char *ptr) {
    Node *a = n->lhs, *b = a->next;
    bool product = n->op == N_MUL, uns = out->is_unsigned;
    bool flags = !product && bits == 64 && fits64(a, uns) && fits64(b, uns);
    i_expr(g, b);
    i_cast(g, b->ty, ty_ullong);
    Words right = save_pair(g);
    i_expr(g, a);
    i_cast(g, a->ty, ty_ullong);
    if (product) {
        full_product(g, save_pair(g), right, a->ty->is_unsigned, b->ty->is_unsigned);
    } else {
        /* If either input can fall outside the destination range use
           one extra word to retain the true sign and the carry. */
        bool add = n->op == N_ADD;
        const char *carry = add ? "adcl" : "sbbl";
        if (!flags) {
            g->saves |= I_SI;
            if (a->ty->is_unsigned)
                i_emit(g, "\txorl %%esi, %%esi\n");
            else
                i_emit(g, "\tmovl %%edx, %%esi\n\tsarl $31, %%esi\n");
            if (!b->ty->is_unsigned)
                i_emit(g, "\tmovl %s, %%ecx\n\tsarl $31, %%ecx\n", right.hi);
        }
        i_emit(g, "\t%s %s, %%eax\n\t%s %s, %%edx\n",
               add ? "addl" : "subl", right.lo, carry, right.hi);
        if (!flags)
            i_emit(g, "\t%s %s, %%esi\n", carry, b->ty->is_unsigned ? "$0" : "%ecx");
    }
    /* MOV preserves the arithmetic flags across the result store. */
    if (ptr) {
        i_emit(g, "\tmovl %s, %%ecx\n", ptr);
        i_store(g, out, "(%ecx)");
    }
    if (!flags) check_width(g, bits, uns, product);
    i_emit(g, "\tset%s %%al\n\tmovzbl %%al, %%eax\n", flags ? (uns ? "c" : "o") : "ne");
}

static void negate_if_negative(I386 *g, const char *lo, const char *hi) {
    const char *done = i_new_label(g);
    i_emit(g, "\ttestl %s, %s\n\tjns %s\n"
              "\tnegl %s\n\tadcl $0, %s\n\tnegl %s\n%s:\n",
           hi, hi, done, lo, hi, hi, done);
}

/* A is in EDX:EAX. A computed B arrives in ESI:EBX and has no direct
   operands. After taking magnitudes, a 32-bit divisor needs two hardware
   DIVs. Otherwise let k = floor(log2(B.hi)). The top
   32+k bits of A are already less than B. Shift the remaining 32-k bits
   into EDI:EDX, accumulating quotient bits in the vacated positions in
   EAX. A full-width divisor takes just one iteration. */
static void divide(I386 *g, bool rem, bool uns, Words b) {
    const char *sign = NULL;
    bool small = uns && b.hi && !strcmp(b.hi, "$0");
    const char *divisor = "%ebx";
    if (small && b.lo[0] != '$') {
        divisor = b.lo;
    } else {
        g->saves |= I_BX;
        if (b.lo)
            i_emit(g, "\tmovl %s, %%ebx\n", b.lo);
    }
    const char *done = NULL;
    if (!small) {
        done = i_new_label(g);
        g->saves |= I_SI | I_DI;
        if (b.hi)
            i_emit(g, "\tmovl %s, %%esi\n", b.hi);
        if (!uns) {
            sign = i_frame(i_slot(g, 4, 4));
            i_emit(g, "\tmovl %%edx, %s\n", sign);
            if (!rem)
                i_emit(g, "\txorl %%esi, %s\n", sign);
            negate_if_negative(g, "%eax", "%edx");
            negate_if_negative(g, "%ebx", "%esi");
        }
        const char *low = i_new_label(g), *loop = i_new_label(g);
        const char *sub = i_new_label(g), *next = i_new_label(g);
        i_emit(g, "\ttestl %%esi, %%esi\n\tjz %s\n"
                  "\txorl %%edi, %%edi\n\tbsrl %%esi, %%ecx\n"
                  "\tshldl %%cl, %%edx, %%edi\n\tshldl %%cl, %%eax, %%edx\n"
                  "\tshll %%cl, %%eax\n\txorb $31, %%cl\n\tincl %%ecx\n%s:\n"
                  "\taddl %%eax, %%eax\n\tadcl %%edx, %%edx\n\tadcl %%edi, %%edi\n"
                  "\tcmpl %%esi, %%edi\n\tjb %s\n\tja %s\n\tcmpl %%ebx, %%edx\n\tjb %s\n"
                  "%s:\n\tsubl %%ebx, %%edx\n\tsbbl %%esi, %%edi\n\tincl %%eax\n"
                  "%s:\n\tdecl %%ecx\n\tjnz %s\n", low, loop, next, sub, next, sub, next, loop);
        if (rem)
            i_emit(g, "\tmovl %%edx, %%eax\n\tmovl %%edi, %%edx\n");
        else
            i_emit(g, "\txorl %%edx, %%edx\n");
        i_emit(g, "\tjmp %s\n%s:\n", done, low);
    }
    i_emit(g, "\tmovl %%eax, %%ecx\n\tmovl %%edx, %%eax\n\txorl %%edx, %%edx\n"
              "\tdivl %s\n\txchgl %%eax, %%ecx\n\tdivl %s\n", divisor, divisor);
    if (rem)
        i_emit(g, "\tmovl %%edx, %%eax\n\txorl %%edx, %%edx\n");
    else
        i_emit(g, "\tmovl %%ecx, %%edx\n");
    if (done)
        i_emit(g, "%s:\n", done);
    if (sign) {
        const char *finish = i_new_label(g);
        i_emit(g, "\tcmpl $0, %s\n\tjns %s\n\tnegl %%eax\n\tadcl $0, %%edx\n"
                  "\tnegl %%edx\n%s:\n", sign, finish, finish);
    }
}

static bool constant_op(I386 *g, NodeKind op, bool uns, uint64_t k) {
    if (op == N_SHL || op == N_SHR) {
        shift_pair(g, op == N_SHL, uns, (int)(k & 63));
        return true;
    }
    /* The reversed comparison needs a non-immediate low operand, so
       compare against the successor for an immediate bound. */
    if (op == N_GT || op == N_LE) {
        if (k == (uns ? UINT64_MAX : (uint64_t)INT64_MAX))
            i_emit(g, "\tmovl $%d, %%eax\n", op == N_LE);
        else
            compare(g, op == N_GT ? N_GE : N_LT, uns, immediate(k + 1));
        return true;
    }
    if (op != N_MUL && op != N_DIV && op != N_MOD)
        return false;
    if ((!k && op == N_MUL) || (op == N_MOD && (k == 1 || (!uns && k == UINT64_MAX)))) {
        i_emit(g, "\txorl %%eax, %%eax\n\tcltd\n");
        return true;
    }
    if (k == 1)
        return true;
    if (k == UINT64_MAX && (op == N_MUL || !uns)) {
        i_emit(g, "\tnegl %%eax\n\tadcl $0, %%edx\n\tnegl %%edx\n");
        return true;
    }
    if (!k || (k & (k - 1)) || (op != N_MUL && !uns))
        return false;
    if (op == N_MOD) {
        Words mask = immediate(k - 1);
        bit_op(g, N_BITAND, mask.lo, "%eax");
        bit_op(g, N_BITAND, mask.hi, "%edx");
    } else {
        int count = 0;
        for (; k > 1; k >>= 1)
            count++;
        shift_pair(g, op == N_MUL, true, count);
    }
    return true;
}

static void binary_pair(I386 *g, NodeKind op, bool uns, Node *rhs) {
    bool shift = op == N_SHL || op == N_SHR;
    if (rhs->kind == N_INT && constant_op(g, op, uns, (uint64_t)rhs->val))
        return;
    Words b = direct(rhs);
    if (!b.lo) {
        Words a = save_pair(g);
        i_expr(g, rhs);
        if (op == N_DIV || op == N_MOD) {
            i_emit(g, "\tmovl %%eax, %%ebx\n\tmovl %%edx, %%esi\n");
            restore_pair(g, a);
        } else if (shift) {
            i_emit(g, "\tmovl %%eax, %%ecx\n");
            restore_pair(g, a);
        } else if (op == N_SUB) {
            i_emit(g, "\tsubl %%eax, %s\n\tsbbl %%edx, %s\n", a.lo, a.hi);
            restore_pair(g, a);
            return;
        } else {
            /* Keep the computed right operand in the accumulator. */
            b = a;
            if (op == N_LT) op = N_GT;
            else if (op == N_GT) op = N_LT;
            else if (op == N_LE) op = N_GE;
            else if (op == N_GE) op = N_LE;
        }
    } else if (shift) {
        i_emit(g, "\tmovl %s, %%ecx\n", b.lo);
    }
    if (shift)
        shift_pair(g, op == N_SHL, uns, -1);
    else if (op == N_DIV || op == N_MOD)
        divide(g, op == N_MOD, uns, b);
    else if (op == N_MUL)
        multiply(g, b);
    else if (op >= N_EQ && op <= N_GE)
        compare(g, op, uns, b);
    else if (op == N_ADD || op == N_SUB) {
        const char *name = op == N_ADD ? "add" : "sub";
        if (!strcmp(b.lo, "$0"))
            i_emit(g, "\t%sl %s, %%edx\n", name, b.hi);
        else
            i_emit(g, "\t%sl %s, %%eax\n\t%sl %s, %%edx\n", name, b.lo,
                   op == N_ADD ? "adc" : "sbb", b.hi);
    } else if (op == N_BITAND || op == N_BITOR || op == N_BITXOR) {
        bit_op(g, op, b.lo, "%eax");
        bit_op(g, op, b.hi, "%edx");
    } else {
        fatal("invalid i386 long long operation");
    }
}

void i_wide(I386 *g, NodeKind op, Type *ty, Node *rhs) {
    int mark = g->used;
    binary_pair(g, op, ty->is_unsigned, rhs);
    g->used = mark > g->live ? mark : g->live;
}
