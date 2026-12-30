#include "i386.h"

static void dynamic_alloc(I386 *g, Node *n) {
    g->dynamic = true;
    int align = n->kind == N_VLA ? n->var->align : 16;
    if (align < i_align()) align = i_align();
    i_expr(g, n->lhs);
    if (n->rhs)
        i_emit(g, "\tmovl %%esp, %s\n", i_frame(-n->rhs->var->offset));
    i_emit(g, "\tsubl %%eax, %%esp\n\tandl $%d, %%esp\n", -align);
    if (n->kind == N_VLA)
        i_emit(g, "\tmovl %%esp, %s\n", i_frame(-n->var->offset));
    else
        i_emit(g, "\tmovl %%esp, %%eax\n");
}

static void count_word(I386 *g, const char *reg) {
    const char *again = i_new_label(g);
    i_emit(g, "%s:\n\tshrl $1, %s\n\tadcl $0, %%ecx\n", again, reg);
    i_emit(g, "\ttestl %s, %s\n\tjne %s\n", reg, reg, again);
}

static void bitop(I386 *g, Node *n) {
    i_expr(g, n->lhs);
    int size = (int)n->lhs->ty->size;
    if (n->builtin == BI_BSWAP) {
        /* BSWAP itself was introduced on the i486. */
        i_emit(g, "\txchgb %%al, %%ah\n");
        if (size >= 4)
            i_emit(g, "\trorl $16, %%eax\n\txchgb %%al, %%ah\n");
        if (size == 8) {
            i_emit(g, "\txchgl %%eax, %%edx\n\txchgb %%al, %%ah\n");
            i_emit(g, "\trorl $16, %%eax\n\txchgb %%al, %%ah\n");
        }
    } else if (n->builtin == BI_POPCOUNT) {
        i_emit(g, "\txorl %%ecx, %%ecx\n");
        count_word(g, "%eax");
        if (size == 8) count_word(g, "%edx");
        i_emit(g, "\tmovl %%ecx, %%eax\n");
    } else {
        bool leading = n->builtin == BI_CLZ;
        const char *op = leading ? "bsrl" : "bsfl";
        if (size == 8) {
            const char *done = i_new_label(g);
            /* Preserve the unused half while the first scan signals zero. */
            if (leading) i_emit(g, "\txchgl %%eax, %%edx\n");
            i_emit(g, "\t%s %%eax, %%eax\n\tjne %s\n", op, done);
            /* LEA preserves the final BSF zero flag needed by ffsll. */
            i_emit(g, "\t%s %%edx, %%eax\n\tleal 32(%%eax), %%eax\n", op);
            i_emit(g, "%s:\n", done);
        } else {
            i_emit(g, "\t%s %%eax, %%eax\n", op);
        }
        if (leading) i_emit(g, "\txorl $31, %%eax\n");
        if (n->builtin == BI_FFS) {
            const char *found = i_new_label(g);
            i_emit(g, "\tjne %s\n\tmovl $-1, %%eax\n%s:\n\tincl %%eax\n", found, found);
        }
    }
}

static void frame_pointer(I386 *g, Node *n) {
    g->needs_frame = true;
    i_emit(g, "\tmovl %%ebp, %%eax\n");
    if (n->lhs->val) {
        const char *again = i_new_label(g);
        i_emit(g, "\tmovl $%d, %%ecx\n%s:\n", (int)n->lhs->val, again);
        i_emit(g, "\tmovl (%%eax), %%eax\n\tdecl %%ecx\n\tjne %s\n", again);
    }
    if (n->builtin == BI_RETURN_ADDRESS)
        i_emit(g, "\tmovl 4(%%eax), %%eax\n");
}

/* Form a double-word result. A mixed product needs a high-word correction
   only if the signed operand was negative. For either checked operation,
   discarded bits must be zero or copies of the retained sign bit. */
static void checked(I386 *g, Node *n) {
    Node *a = n->lhs, *b = a->next, *dest = b->next;
    bool save = n->builtin == BI_OVERFLOW;
    Type *type = save ? dest->ty->base : dest->ty;
    int bits = save ? (int)type->size * 8 : (int)dest->val;
    const char *ptr = NULL;
    if (save) {
        ptr = i_frame(i_slot(g, 4, 4));
        i_expr(g, dest);
        i_emit(g, "\tmovl %%eax, %s\n", ptr);
    }
    if (a->ty->size > 4 || b->ty->size > 4 || bits > 32) {
        i_checked_wide(g, n, type, bits, ptr);
        return;
    }
    const char *tmp = i_frame(i_slot(g, 4, 4));
    i_expr(g, a);
    i_emit(g, "\tmovl %%eax, %s\n", tmp);
    i_expr(g, b);
    i_emit(g, "\tmovl %%eax, %%ecx\n\tmovl %s, %%eax\n", tmp);
    bool ua = a->ty->is_unsigned, ub = b->ty->is_unsigned;
    if (n->op != N_MUL) {
        bool add = n->op == N_ADD;
        i_emit(g, ua ? "\txorl %%edx, %%edx\n" : "\tcltd\n");
        if (!ub) {
            g->saves |= I_BX;
            i_emit(g, "\tmovl %%ecx, %%ebx\n\tsarl $31, %%ebx\n");
        }
        i_emit(g, "\t%s %%ecx, %%eax\n\t%s %s, %%edx\n", add ? "addl" : "subl",
               add ? "adcl" : "sbbl", ub ? "$0" : "%ebx");
    } else if (ua == ub) {
        i_emit(g, "\t%s %%ecx\n", ua ? "mull" : "imull");
    } else {
        g->saves |= I_BX;
        i_emit(g, "\tmovl %s, %%ebx\n\tsarl $31, %%ebx\n", ua ? "%ecx" : "%eax");
        i_emit(g, "\tandl %s, %%ebx\n\tmull %%ecx\n\tsubl %%ebx, %%edx\n", ua ? "%eax" : "%ecx");
    }
    if (save) {
        i_emit(g, "\tmovl %s, %%ecx\n", ptr);
        i_store(g, type, "(%ecx)");
    }
    if (type->is_unsigned) {
        if (bits < 32)
            i_emit(g, "\tshrl $%d, %%eax\n\torl %%eax, %%edx\n", bits);
        else
            i_emit(g, "\ttestl %%edx, %%edx\n");
    } else {
        i_emit(g, "\tmovl %%eax, %%ecx\n\tsarl $31, %%ecx\n\txorl %%ecx, %%edx\n");
        if (bits < 32)
            i_emit(g, "\tsarl $%d, %%eax\n\txorl %%ecx, %%eax\n\torl %%eax, %%edx\n", bits - 1);
    }
    i_emit(g, "\tsetne %%al\n\tmovzbl %%al, %%eax\n");
}

void i_builtin(I386 *g, Node *n) {
    if (n->kind == N_ALLOCA || n->kind == N_VLA) {
        dynamic_alloc(g, n);
        return;
    }
    switch (n->builtin) {
    case BI_PREFETCH:
        i_discard(g, n->lhs); /* no prefetch instruction on i386 */
        break;
    case BI_TRAP:
        i_emit(g, "\tud2\n");
        break;
    case BI_CONSTANT_P: case BI_OBJECT_SIZE: {
        int64_t value;
        if (!fold_builtin(n, &value))
            error_tok(n->tok, "cannot evaluate builtin");
        i_emit(g, "\tmovl $%d, %%eax\n", (int)value);
        break;
    }
    case BI_FRAME_ADDRESS: case BI_RETURN_ADDRESS:
        frame_pointer(g, n);
        break;
    case BI_BSWAP: case BI_POPCOUNT: case BI_CTZ: case BI_CLZ: case BI_FFS:
        bitop(g, n);
        break;
    case BI_OVERFLOW: case BI_OVERFLOW_P:
        checked(g, n);
        break;
    case BI_ATOMIC_LOAD: case BI_ATOMIC_STORE: case BI_ATOMIC_XCHG:
    case BI_ATOMIC_CAS: case BI_ATOMIC_ADD: case BI_ATOMIC_SUB:
    case BI_ATOMIC_AND: case BI_ATOMIC_OR: case BI_ATOMIC_XOR: case BI_FENCE:
        i_atomic_builtin(g, n);
        break;
    default:
        error_tok(n->tok, "builtin unsupported on i386");
    }
}
