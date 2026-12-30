#include "i386.h"

/* Integer rvalues narrower than a register are already sign- or zero-
   extended. A no-op cast can therefore leave the accumulator untouched. */
static void set_flag(I386 *g, const char *cc) {
    i_emit(g, "\tset%s %%al\n\tmovzbl %%al, %%eax\n", cc);
}

static void test_value(I386 *g, Type *ty) {
    if (integer(ty) && ty->size == 8)
        i_emit(g, "\torl %%edx, %%eax\n");
    else
        i_emit(g, "\ttestl %%eax, %%eax\n");
}

void i_cast(I386 *g, Type *from, Type *to) {
    if (from == to || to->kind == TY_VOID || to->kind == TY_PTR || aggregate(to))
        return;
    if (to->kind == TY_BOOL) {
        if (from->kind != TY_BOOL) {
            test_value(g, from);
            set_flag(g, "ne");
        }
    } else if (to->size == 8) {
        /* GNU i386 extends a direct pointer cast through signed intptr_t. */
        if (from->size != 8) {
            if (from->is_unsigned && from->kind != TY_PTR)
                i_emit(g, "\txorl %%edx, %%edx\n");
            else
                i_emit(g, "\tcltd\n");
        }
    } else if (to->size < 4 && (from->size > to->size ||
               (from->is_unsigned != to->is_unsigned &&
                (from->size == to->size || to->is_unsigned)))) {
        i_emit(g, "\tmov%c%cl %%a%c, %%eax\n", to->is_unsigned ? 'z' : 's',
               to->size == 1 ? 'b' : 'w', to->size == 1 ? 'l' : 'x');
    }
}

static void immediate(I386 *g, const char *reg, int32_t value) {
    if (!value)
        i_emit(g, "\txorl %s, %s\n", reg, reg);
    else if (value == -1)
        i_emit(g, "\torl $-1, %s\n", reg);
    else
        i_emit(g, "\tmovl $%d, %s\n", value, reg);
}

/* Strip conversions that keep the low register intact. In particular,
   don't strip an array-to-pointer cast or load only half a volatile pair. */
static Node *leaf(Node *n) {
    while (n->kind == N_CAST && n->ty->size == 4 && !floating(n->ty) &&
           (integer(n->lhs->ty) || n->lhs->ty->kind == TY_PTR) && n->lhs->ty->size <= 4)
        n = n->lhs;
    return n;
}

static const char *direct(Node *n) {
    if (!n->ty->is_atomic && (n->kind == N_VAR || n->kind == N_MEMBER || n->kind == N_DEREF))
        return i_memory(n, 0);
    return NULL;
}

static bool commutative(NodeKind op) {
    return op == N_ADD || op == N_MUL || op == N_BITAND || op == N_BITOR || op == N_BITXOR;
}

/* Find a second operand without clobbering EAX. For arbitrary trees
   spill to an EBP slot so a nested alloca can move ESP freely. If order
   permits, use that slot directly and keep the right operand in EAX. */
static const char *operand(I386 *g, Node *rhs, NodeKind *op) {
    bool need_reg = *op == N_SHL || *op == N_SHR;
    Node *v = leaf(rhs);
    if (v->kind == N_INT) {
        if (!need_reg && *op != N_DIV && *op != N_MOD)
            return format("$%d", (int32_t)v->val);
        immediate(g, "%ecx", (int32_t)v->val);
    } else {
        const char *m = direct(v);
        if (!m && v->ty->size <= 4 && !v->ty->is_atomic &&
            (v->kind == N_DEREF || (v->kind == N_MEMBER && !v->field->bitfield))) {
            int disp = 0;
            const char *ptr = i_pointer_slot(v, &disp);
            if (ptr) {
                i_emit(g, "\tmovl %s, %%ecx\n", ptr);
                m = disp ? format("%d(%%ecx)", disp) : "(%ecx)";
            }
        }
        if (m && v->ty->size == 4) {
            if (!need_reg)
                return m;
            i_emit(g, "\tmovl %s, %%ecx\n", m);
        } else if (m && (v->ty->size == 1 || v->ty->size == 2)) {
            i_emit(g, "\tmov%c%cl %s, %%ecx\n", v->ty->is_unsigned ? 'z' : 's',
                   v->ty->size == 1 ? 'b' : 'w', m);
        } else {
            const char *saved = i_frame(i_slot(g, 4, 4));
            i_emit(g, "\tmovl %%eax, %s\n", saved);
            i_expr(g, rhs);
            if (commutative(*op))
                return saved;
            if (*op >= N_EQ && *op <= N_GE) {
                static const NodeKind swapped[] = {N_EQ, N_NE, N_GT, N_GE, N_LT, N_LE};
                *op = swapped[*op - N_EQ];
                return saved;
            }
            i_emit(g, "\tmovl %%eax, %%ecx\n\tmovl %s, %%eax\n", saved);
        }
    }
    return "%ecx";
}

static const char *condition(NodeKind op, bool uns, bool yes) {
    static const char *signed_cc[] = {"e", "ne", "l", "le", "g", "ge"};
    static const char *unsigned_cc[] = {"e", "ne", "b", "be", "a", "ae"};
    static const NodeKind inverse[] = {N_NE, N_EQ, N_GE, N_GT, N_LE, N_LT};
    if (!yes)
        op = inverse[op - N_EQ];
    return (uns ? unsigned_cc : signed_cc)[op - N_EQ];
}

/* A promoted byte or word can be compared in memory when the constant is
   representable in its original type and promotion preserves ordering. */
const char *i_compare(I386 *g, Node *n, bool yes) {
    Node *a = n->lhs, *b = n->rhs;
    NodeKind op = n->kind;
    bool uns = a->ty->is_unsigned;
    int mark = g->used;
    if (b->kind == N_INT) {
        Node *v = leaf(a);
        const char *m = direct(v);
        int32_t k = (int32_t)b->val;
        if (m && v->ty->size == 4) {
            i_emit(g, "\tcmpl $%d, %s\n", k, m);
            return condition(n->kind, uns, yes);
        }
        if (m && (v->ty->size == 1 || v->ty->size == 2)) {
            bool u = v->ty->is_unsigned;
            bool byte = v->ty->size == 1;
            int32_t narrowed = byte ? (u ? (int32_t)(uint8_t)k : (int8_t)k)
                                    : (u ? (int32_t)(uint16_t)k : (int16_t)k);
            if (k == narrowed && (u || !uns || n->kind <= N_NE)) {
                i_emit(g, "\tcmp%c $%d, %s\n", byte ? 'b' : 'w', k, m);
                return condition(n->kind, u, yes);
            }
        }
    }
    i_expr(g, a);
    if (b->kind == N_INT && !b->val)
        i_emit(g, "\ttestl %%eax, %%eax\n");
    else {
        const char *rhs = operand(g, b, &op);
        i_emit(g, "\tcmpl %s, %%eax\n", rhs);
    }
    g->used = mark;
    return condition(op, uns, yes);
}

static bool simple_constant(I386 *g, NodeKind op, int32_t k) {
    if (op == N_ADD || op == N_SUB) {
        if (!k)
            return true;
        if (k == 1 || k == -1) {
            i_emit(g, "\t%sl %%eax\n", (k == 1) == (op == N_ADD) ? "inc" : "dec");
            return true;
        }
    } else if (op == N_MUL) {
        if (!k)
            immediate(g, "%eax", 0);
        else if (k == -1)
            i_emit(g, "\tnegl %%eax\n");
        else if (!((uint32_t)k & ((uint32_t)k - 1))) {
            int shift = 0;
            for (uint32_t p = (uint32_t)k; p > 1; p >>= 1)
                shift++;
            if (shift)
                i_emit(g, "\tshll $%d, %%eax\n", shift);
        } else
            return false;
        return true;
    } else if (op == N_BITAND || op == N_BITOR || op == N_BITXOR) {
        uint32_t changed = op == N_BITAND ? ~(uint32_t)k : (uint32_t)k;
        const char *name = op == N_BITAND ? "and" : op == N_BITOR ? "or" : "xor";
        if (!changed)
            return true;
        if (op == N_BITAND && (k == 255 || k == 65535)) {
            i_emit(g, "\tmov%sl %%a%c, %%eax\n", k == 255 ? "zb" : "zw", k == 255 ? 'l' : 'x');
            return true;
        }
        if (changed <= UINT16_MAX) {
            if (changed <= UINT8_MAX)
                i_emit(g, "\t%sb $%d, %%al\n", name, (uint8_t)k);
            else if (!(changed & 255))
                i_emit(g, "\t%sb $%d, %%ah\n", name, (uint8_t)((uint32_t)k >> 8));
            else
                i_emit(g, "\t%sw $%d, %%ax\n", name, (uint16_t)k);
            return true;
        }
    }
    return false;
}

void i_binary(I386 *g, NodeKind op, Type *ty, Node *rhs) {
    if (floating(ty) || is_complex(ty) || int128(ty))
        error_tok(rhs->tok, "unsupported i386 arithmetic type '%s'", type_name(ty));
    if (ty->size == 8) {
        i_wide(g, op, ty, rhs);
        return;
    }
    if (op == N_SHL || op == N_SHR) {
        const char *insn = op == N_SHL ? "shl" : ty->is_unsigned ? "shr" : "sar";
        if (rhs->kind == N_INT) {
            int bits = rhs->val & 31;
            if (bits)
                i_emit(g, "\t%sl $%d, %%eax\n", insn, bits);
        } else {
            operand(g, rhs, &op);
            i_emit(g, "\t%sl %%cl, %%eax\n", insn);
        }
        return;
    }
    if (rhs->kind == N_INT && simple_constant(g, op, (int32_t)rhs->val))
        return;
    const char *src = operand(g, rhs, &op);
    if (op == N_DIV || op == N_MOD) {
        if (ty->is_unsigned)
            i_emit(g, "\txorl %%edx, %%edx\n\tdivl %s\n", src);
        else
            i_emit(g, "\tcltd\n\tidivl %s\n", src);
        if (op == N_MOD)
            i_emit(g, "\tmovl %%edx, %%eax\n");
        return;
    }
    const char *opname;
    switch (op) {
    case N_ADD: opname = "add"; break;
    case N_SUB: opname = "sub"; break;
    case N_MUL: opname = "imul"; break;
    case N_BITAND: opname = "and"; break;
    case N_BITOR: opname = "or"; break;
    case N_BITXOR: opname = "xor"; break;
    default: error_tok(rhs->tok, "unsupported i386 binary operation");
    }
    i_emit(g, "\t%sl %s, %%eax\n", opname, src);
}

static void boolean(I386 *g, Node *n, bool yes) {
    while (n->kind == N_NOT) {
        n = n->lhs;
        yes = !yes;
    }
    if (n->kind >= N_EQ && n->kind <= N_GE && n->lhs->ty->size <= 4)
        set_flag(g, i_compare(g, n, yes));
    else {
        i_expr(g, n);
        if (n->ty->kind == TY_BOOL || (n->kind >= N_EQ && n->kind <= N_LOR)) {
            if (!yes)
                i_emit(g, "\txorb $1, %%al\n");
        } else {
            test_value(g, n->ty);
            set_flag(g, yes ? "ne" : "e");
        }
    }
}

static void emit_expr(I386 *g, Node *n) {
    if (floating(n->ty) || is_complex(n->ty) || int128(n->ty))
        error_tok(n->tok, "unsupported i386 value type '%s'", type_name(n->ty));
    switch (n->kind) {
    case N_NOP:
        break;
    case N_INT:
        immediate(g, "%eax", (int32_t)n->val);
        if (n->ty->size == 8)
            immediate(g, "%edx", (int32_t)((uint64_t)n->val >> 32));
        break;
    case N_VAR: case N_DEREF: case N_MEMBER: case N_COMPOUND:
        i_read(g, n);
        break;
    case N_ADDR:
        i_addr(g, n->lhs);
        break;
    case N_LABEL_ADDR: {
        const char *label = i_label(g, n->label);
        if (opt.i386_pic)
            i_pic_addr(g, label, true);
        else
            i_emit(g, "\tmovl $%s, %%eax\n", label);
        break;
    }
    case N_CAST:
        if (n->ty->kind == TY_VOID)
            i_discard(g, n->lhs);
        else if (n->ty->kind == TY_BOOL)
            boolean(g, n->lhs, true);
        else {
            i_expr(g, n->lhs);
            i_cast(g, n->lhs->ty, n->ty);
        }
        break;
    case N_NEG: case N_BITNOT:
        i_expr(g, n->lhs);
        if (n->kind == N_NEG) {
            i_emit(g, "\tnegl %%eax\n");
            if (n->ty->size == 8)
                i_emit(g, "\tadcl $0, %%edx\n\tnegl %%edx\n");
        } else {
            i_emit(g, "\tnotl %%eax\n");
            if (n->ty->size == 8)
                i_emit(g, "\tnotl %%edx\n");
        }
        break;
    case N_NOT:
        boolean(g, n->lhs, false);
        break;
    case N_COND: {
        Node *a = n->ctrl->then, *b = n->ctrl->els;
        if (a->kind == N_INT && b->kind == N_INT &&
            ((a->val == 1 && !b->val) || (b->val == 1 && !a->val))) {
            boolean(g, n->ctrl->cond, a->val != 0);
            if (n->ty->size == 8)
                i_emit(g, "\txorl %%edx, %%edx\n");
            break;
        }
        const char *other = i_new_label(g), *done = i_new_label(g);
        i_branch(g, n->ctrl->cond, other, false);
        i_expr(g, n->ctrl->then);
        i_emit(g, "\tjmp %s\n%s:\n", done, other);
        i_expr(g, n->ctrl->els);
        i_emit(g, "%s:\n", done);
        break;
    }
    case N_LAND: case N_LOR: {
        const char *no = i_new_label(g), *done = i_new_label(g);
        i_branch(g, n, no, false);
        i_emit(g, "\tmovl $1, %%eax\n\tjmp %s\n%s:\n\txorl %%eax, %%eax\n%s:\n", done, no, done);
        break;
    }
    case N_COMMA:
        i_discard(g, n->lhs);
        i_expr(g, n->rhs);
        break;
    case N_ASSIGN: case N_UPDATE: case N_ZERO: case N_COPY:
        i_assign(g, n, false);
        break;
    case N_CALL:
        i_call(g, n);
        break;
    case N_VA_START: case N_VA_ARG: case N_VA_END: case N_VA_COPY:
        i_va(g, n);
        break;
    case N_ALLOCA: case N_VLA: case N_BUILTIN:
        i_builtin(g, n);
        break;
    case N_STMT_EXPR:
        for (Node *s = n->body; s; s = s->next) {
            if (!s->next && s->kind == N_EXPR && n->ty->kind != TY_VOID)
                i_expr(g, s->lhs);
            else
                i_stmt(g, s);
        }
        if (n->rhs)
            i_emit(g, "\tmovl %s, %%esp\n", i_frame(-n->rhs->var->offset));
        break;
    default: {
        if (n->kind < N_ADD || n->kind > N_GE)
            error_tok(n->tok, "unsupported i386 expression");
        Node *left = n->lhs, *right = n->rhs;
        if (n->kind >= N_EQ && left->ty->size <= 4) {
            set_flag(g, i_compare(g, n, true));
            break;
        }
        if (left->ty->size == 4 && commutative(n->kind) &&
            right->kind != N_INT && !direct(leaf(right)) &&
            (left->kind == N_INT || direct(leaf(left)))) {
            left = n->rhs;
            right = n->lhs;
        }
        i_expr(g, left);
        i_binary(g, n->kind, n->lhs->ty, right);
        break;
    }
    }
}

void i_expr(I386 *g, Node *n) {
    if (++g->depth > 4096)
        error_tok(n->tok, "i386 expression too deeply nested");
    int mark = g->used;
    emit_expr(g, n);
    /* A pointer result can point into an aggregate temporary. */
    if (n->ty->kind == TY_VOID || integer(n->ty))
        g->used = mark;
    g->depth--;
}

void i_discard(I386 *g, Node *n) {
    if (!n || n->kind == N_INT)
        return;
    int mark = g->used;
    if (n->kind == N_ASSIGN || n->kind == N_UPDATE || n->kind == N_ZERO || n->kind == N_COPY)
        i_assign(g, n, true);
    else
        i_expr(g, n);
    g->used = mark;
}
