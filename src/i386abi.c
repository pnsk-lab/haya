#include "i386.h"

/* i386 SysV arguments occupy consecutive 32-bit words. With regparm, the
   first words go in EAX, EDX, ECX. A value that cannot fit in the remaining
   registers exhausts the bank and goes entirely on the stack. */
static const char *regs[] = { "%eax", "%edx", "%ecx" };

typedef struct {
    int gp, limit;
    int stack;    /* bytes passed on the stack */
    int pop;      /* hidden return pointer removed by the callee */
} Layout;

static int width(Type *ty, Token *where) {
    if (floating(ty) || is_complex(ty) || int128(ty))
        error_tok(where, "unsupported i386 ABI type '%s'", type_name(ty));
    if (ty->size < 0 || ty->size > INT_MAX - 3)
        error_tok(where, "invalid i386 argument size");
    return ((int)ty->size + 3) & -4;
}

static Layout layout(Type *ft, Token *where) {
    Layout l = {0};
    l.limit = ft->variadic ? 0 : ft->regparm;
    if (aggregate(ft->base)) {
        if (l.limit)
            l.gp = 1;
        else {
            l.stack = 4;
            /* A variadic regparm function receives even its hidden pointer
               on the stack, but the caller still cleans up all the words. */
            l.pop = ft->regparm ? 0 : 4;
        }
    } else if (ft->base->kind != TY_VOID)
        width(ft->base, where);
    return l;
}

static int place(Layout *l, int size, Token *where) {
    int start = l->gp;
    if (size / 4 <= l->limit - start) {
        l->gp += size / 4;
        return start;
    }
    l->gp = l->limit;
    if (size > INT_MAX - 32 - l->stack)
        error_tok(where, "i386 argument area too large");
    l->stack += size;
    return -1;
}

void i_params(I386 *g) {
    Type *ft = g->fn->var->ty;
    Layout l = layout(ft, g->fn->var->tok);
    g->ret_pop = l.pop;
    if (aggregate(ft->base)) {
        if (l.limit) {
            g->sret = i_slot(g, 4, 4);
            i_emit(g, "\tmovl %%eax, %s\n", i_frame(g->sret));
        } else
            g->sret = 8;
    }
    for (Param *p = ft->params; p; p = p->next) {
        int size = width(p->ty, p->name);
        int stack = l.stack;
        int gp = place(&l, size, p->name);
        Var *v = p->var;
        if (gp < 0) {
            v->offset = -(8 + stack);
            continue;
        }
        int off = i_slot(g, size, v->align < 4 ? 4 : v->align);
        v->offset = -off;
        if (v->used || !opt.optimize)
            for (int i = 0; i < size; i += 4)
                i_emit(g, "\tmovl %s, %s\n", regs[gp++], i_frame(off + i));
    }
    g->varargs = 8 + l.stack;

    /* The incoming area has word-aligned entries even for a record with
       stricter alignment. Copy such entries after saving all registers. */
    for (Param *p = ft->params; p; p = p->next) {
        Var *v = p->var;
        if (v->offset >= 0 || v->align <= 4)
            continue;
        int src = -v->offset;
        if (v->align <= i_align() && (src - 8) % v->align == 0)
            continue;
        int dst = i_slot(g, width(p->ty, p->name), v->align);
        v->offset = -dst;
        i_load(g, v->ty, i_frame(src));
        i_store(g, v->ty, i_frame(dst));
    }
}

void i_return(I386 *g, Node *value) {
    if (!value)
        return;
    i_expr(g, value);
    if (g->sret) {
        i_emit(g, "\tmovl %s, %%edx\n", i_frame(g->sret));
        i_store(g, g->fn->var->ty->base, "(%edx)");
    }
}

typedef struct {
    Node *n;
    int gp, size;
    int slot;
    const char *addr;
    const char *mem;
} Arg;

/* An address whose calculation cannot perturb any argument registers. */
static Node *address(Node *n) {
    while (n->kind == N_CAST && n->ty->kind == TY_PTR)
        n = n->lhs;
    if (n->kind == N_ADDR)
        return n->lhs;
    if (n->ty->kind == TY_FUNC || n->ty->kind == TY_ARRAY)
        return n;
    return NULL;
}

static bool simple(Arg *a) {
    Node *n = a->n;
    /* Do not load beyond the object when the final word is only partial. */
    if (aggregate(n->ty) && a->size != n->ty->size)
        return false;
    while (n->kind == N_CAST && n->ty->size == 4 && n->lhs->ty->size <= 4 &&
           (integer(n->lhs->ty) || n->lhs->ty->kind == TY_PTR))
        n = n->lhs;
    Node *base = address(n);
    if (base)
        return (a->addr = i_memory(base, 0)) != NULL;
    if (n->kind != N_INT) {
        if (n->ty->is_volatile || n->ty->is_atomic)
            return false;
        a->mem = i_memory(n, 0);
        if (!a->mem)
            return false;
    }
    a->n = n;
    return true;
}

static void stage(I386 *g, Arg *a) {
    a->slot = i_slot(g, a->size, 4);
    i_expr(g, a->n);
    const char *mem = i_frame(a->slot);
    if (aggregate(a->n->ty))
        i_store(g, a->n->ty, mem);
    else {
        i_emit(g, "\tmovl %%eax, %s\n", mem);
        if (a->size == 8)
            i_emit(g, "\tmovl %%edx, %s\n", i_frame(a->slot + 4));
    }
}

static void send_word(I386 *g, Arg *a, int off, const char *reg) {
    const char *operand;
    if (a->n->kind == N_INT) {
        int32_t v = (int32_t)((uint64_t)a->n->val >> (8 * off));
        if (reg && (!v || (opt.x86_bits == 16 && v > 0 && v <= 255))) {
            i_emit(g, "\txorl %s, %s\n", reg, reg);
            if (v)
                i_emit(g, "\tmovb $%d, %%%cl\n", v, reg[2]);
            return;
        }
        operand = format("$%d", v);
    } else if (a->addr) {
        if (!reg && !strchr(a->addr, '(')) {
            i_emit(g, "\tpushl $%s\n", a->addr);
            return;
        }
        i_emit(g, "\tleal %s, %s\n", a->addr, reg ? reg : "%eax");
        if (!reg)
            i_emit(g, "\tpushl %%eax\n");
        return;
    } else if (a->mem) {
        Type *ty = a->n->ty;
        if (ty->size < 4) {
            i_emit(g, "\tmov%c%cl %s, %s\n", ty->is_unsigned ? 'z' : 's',
                   ty->size == 1 ? 'b' : 'w', a->mem, reg ? reg : "%eax");
            if (!reg)
                i_emit(g, "\tpushl %%eax\n");
            return;
        }
        operand = off ? i_memory(a->n, off) : a->mem;
    } else
        operand = i_frame(a->slot + off);
    if (reg)
        i_emit(g, "\tmovl %s, %s\n", operand, reg);
    else
        i_emit(g, "\tpushl %s\n", operand);
}

/* The 32-bit vDSO cannot import an external retpoline. Use a local
   sequence preserving the three regparm argument registers and EBX. */
void i_indirect(I386 *g, bool call) {
    const char *reg = call ? "%esi" : "%eax";
    if (indirect_mode(g->fn->var) != THUNK_INLINE) {
        i_emit(g, "\t%s *%s\n", call ? "call" : "jmpl", reg);
        return;
    }
    const char *body = i_new_label(g), *site = i_new_label(g);
    const char *trap = i_new_label(g), *target = i_new_label(g);
    if (call)
        i_emit(g, "\tjmp %s\n%s:\n", site, body);
    i_emit(g, "\tcall %s\n%s:\n\tpause\n\tlfence\n\tjmp %s\n", target, trap, trap);
    i_emit(g, "%s:\n\tmovl %s, (%%esp)\n\tret\n", target, reg);
    if (call)
        i_emit(g, "%s:\n\tcall %s\n", site, body);
}

void i_call(I386 *g, Node *n) {
    Type *ft = n->lhs->ty->base;
    Layout l = layout(ft, n->tok);
    int result = 0;
    if (aggregate(n->ty)) {
        result = i_slot(g, width(n->ty, n->tok), n->ty->align);
        g->live = g->used;
    }
    int mark = g->used;
    Node *fn = address(n->lhs);
    const char *callee;
    bool plt = false;
    if (fn && fn->kind == N_VAR && fn->ty->kind == TY_FUNC) {
        Symbol *s = fn->var->sym;
        callee = i_symbol(s);
        plt = opt.i386_pic && !s->local && !symbol_hidden(s);
        if (plt) callee = format("%s@PLT", callee);
    } else {
        const char *mem = i_memory(n->lhs, 0);
        if (!mem) {
            i_expr(g, n->lhs);
            mem = i_frame(i_slot(g, 4, 4));
            i_emit(g, "\tmovl %%eax, %s\n", mem);
        }
        callee = format("*%s", mem);
    }

    /* Stage effectful expressions before touching ESP. This keeps nested
       calls and alloca independent of outgoing argument storage. */
    int count = 0;
    for (Node *x = n->rhs; x; x = x->next)
        count++;
    Arg small[6] = {0};
    Arg *args = count <= 6 ? small : ARRAY(Arg, count);
    Arg *pending = NULL;
    int i = 0;
    for (Node *x = n->rhs; x; x = x->next) {
        Arg *a = &args[i++];
        a->n = x;
        a->size = width(x->ty, x->tok);
        a->gp = place(&l, a->size, x->tok);
        if (!simple(a)) {
            if (pending)
                stage(g, pending);
            pending = a;
        }
    }
    if (pending) {
        /* A final stack argument can be pushed immediately from EDX:EAX. */
        if (pending->gp < 0 && pending == &args[count - 1]) {
            i_expr(g, pending->n);
        } else if (l.stack || aggregate(pending->n->ty)) {
            stage(g, pending);
            pending = NULL;
        } else {
            i_expr(g, pending->n);
            if (pending->gp) {
                if (pending->size == 8)
                    i_emit(g, "\tmovl %%edx, %%ecx\n");
                i_emit(g, "\tmovl %%eax, %s\n", regs[pending->gp]);
            }
        }
    }
    int pad = (0u - (unsigned)g->sp - (unsigned)l.stack) & (i_align() - 1);
    if (pad)
        i_emit(g, "\tsubl $%d, %%esp\n", pad);
    for (int j = count - 1; j >= 0; j--) {
        Arg *a = &args[j];
        if (a->gp >= 0)
            continue;
        if (a->size > 16 || (a == pending && aggregate(a->n->ty))) {
            if (a != pending)
                i_emit(g, "\tleal %s, %%eax\n", a->mem ? a->mem : i_frame(a->slot));
            i_emit(g, "\tsubl $%d, %%esp\n", a->size);
            i_store(g, a->n->ty, "(%esp)");
        } else if (a == pending) {
            if (a->size == 8)
                i_emit(g, "\tpushl %%edx\n");
            i_emit(g, "\tpushl %%eax\n");
        } else {
            for (int k = a->size - 4; k >= 0; k -= 4)
                send_word(g, a, k, NULL);
        }
    }
    if (aggregate(n->ty)) {
        i_emit(g, "\tleal %s, %%eax\n", i_frame(result));
        if (!l.limit)
            i_emit(g, "\tpushl %%eax\n");
    }
    for (int j = 0; j < count; j++) {
        Arg *a = &args[j];
        if (a->gp >= 0 && a != pending)
            for (int k = 0; k < a->size; k += 4)
                send_word(g, a, k, regs[a->gp + k / 4]);
    }
    if (*callee == '*' && (opt.indirect_register || indirect_mode(g->fn->var) == THUNK_INLINE)) {
        g->saves |= I_SI;
        i_emit(g, "\tmovl %s, %%esi\n", callee + 1);
        i_indirect(g, true);
    } else {
        if (plt) i_emit(g, "\tmovl %s, %%ebx\n", i_got(g));
        i_emit(g, "\tcall %s\n", callee);
    }
    int clean = pad + l.stack - l.pop;
    if (clean)
        i_emit(g, "\taddl $%d, %%esp\n", clean);
    if (integer(n->ty) && n->ty->size < 4)
        i_cast(g, ty_int, n->ty->kind == TY_BOOL ? ty_uchar : n->ty);
    g->used = mark;
}

void i_va(I386 *g, Node *n) {
    Node *ptr = address(n->lhs);
    const char *mem = ptr ? i_memory(ptr, 0) : NULL;
    if (n->kind == N_VA_END) {
        if (!mem)
            i_discard(g, n->lhs);
        return;
    }
    if (n->kind == N_VA_COPY) {
        i_expr(g, n->rhs);
        if (!mem) {
            int slot = i_slot(g, 4, 4);
            i_emit(g, "\tmovl %%eax, %s\n", i_frame(slot));
            i_expr(g, n->lhs);
            i_emit(g, "\tmovl %s, %%edx\n\tmovl %%edx, (%%eax)\n", i_frame(slot));
        } else
            i_emit(g, "\tmovl %%eax, %s\n", mem);
        return;
    }
    if (!mem) {
        i_expr(g, n->lhs);
        i_emit(g, "\tmovl %%eax, %%ecx\n");
        mem = "(%ecx)";
    }
    if (n->kind == N_VA_START) {
        i_emit(g, "\tleal %s, %%eax\n\tmovl %%eax, %s\n", i_frame(g->varargs), mem);
    } else {
        i_emit(g, "\tmovl %s, %%eax\n\taddl $%d, %s\n", mem, width(n->ty, n->tok), mem);
        if (!aggregate(n->ty))
            i_load(g, n->ty, "(%eax)");
    }
}
