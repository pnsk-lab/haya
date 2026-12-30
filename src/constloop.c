#include "parse.h"

/* Interpret small integer reductions before expanding static inline calls.
   Track only unaliased scalar locals. Evaluation never mutates the AST and
   fails closed on a nonlocal write, a call, or an unknown control edge. */
typedef struct {
    Object *obj;
    Var *locals[8];
    int64_t values[8];
    Symbol *tables[4];
    int budget;
    Node *returned;
} State;

static bool plain(Type *ty) {
    return integer(ty) && ty->size > 0 && ty->size <= 8 &&
           !ty->is_volatile && !ty->is_atomic;
}

/* Read only a private array's own initializer bytes. Even a const integer
   table can contain linker relocations; inspect those once per table. */
static bool immutable(State *st, Var *v) {
    Symbol *s = v->sym;
    if (!s || !s->local || !v->defined || !s->readonly || s->weak ||
        s->asm_referenced || s->alias || s->section_name ||
        (s->sec != SEC_DATA && s->sec != SEC_BSS))
        return false;
    for (size_t i = 0; i < COUNT(st->tables); ++i) {
        if (st->tables[i] == s)
            return true;
        if (st->tables[i])
            continue;
        Vec *refs = &st->obj->sec[s->sec].relocs;
        for (int j = 0; j < refs->len; j++) {
            Reloc *r = refs->data[j];
            if (r->offset >= s->value && r->offset - s->value < s->size)
                return false;
        }
        st->tables[i] = s;
        return true;
    }
    return false;
}

static bool value(State *st, Node *n, int64_t *result, unsigned depth);

static bool element(State *st, Node *n, Node *p, int64_t *result, unsigned depth) {
    if (p->kind != N_ADD || p->lhs->kind != N_CAST || p->lhs->lhs->kind != N_VAR)
        return false;
    Var *v = p->lhs->lhs->var;
    if (v->ty->kind != TY_ARRAY || !n->ty->is_const || !immutable(st, v))
        return false;
    Type *item = v->ty->base;
    if (!item->is_const || item->is_volatile || item->is_atomic || item->size <= 0)
        return false;
    Symbol *s = v->sym;
    size_t width = n->ty->size, stride = item->size;
    int64_t offset;
    /* Pointer arithmetic has already scaled the subscript to bytes. */
    if (!value(st, p->rhs, &offset, depth + 1) || offset < 0 || offset % stride ||
        s->size < stride || (uint64_t)offset > s->size - stride)
        return false;
    if (n->kind == N_MEMBER) {
        Field *f = n->field;
        if (item->kind != TY_STRUCT || !compatible(item, n->lhs->ty) || f->bitfield ||
            f->offset < 0 || stride < width || (size_t)f->offset > stride - width)
            return false;
        offset += f->offset;
    } else if (item != n->ty) {
        return false;
    }
    Node raw = {.kind = N_INT, .ty = n->ty};
    if (s->sec == SEC_DATA)
        memcpy(&raw.val, st->obj->sec[SEC_DATA].buf.data + s->value + offset, width);
    Constant c;
    if (!evaluate(&raw, &c))
        return false;
    *result = c.i;
    return true;
}

/* Reuse the normal constant evaluator on one typed operation at a time.
   This preserves integer promotions, truncation and signed comparisons. */
static bool value(State *st, Node *n, int64_t *result, unsigned depth) {
    if (--st->budget < 0 || depth > 32 || !plain(n->ty))
        return false;
    if (n->kind == N_INT) {
        *result = n->val;
        return true;
    }
    if (n->kind == N_DEREF)
        return st->obj && element(st, n, n->lhs, result, depth);
    if (n->kind == N_VAR) {
        for (size_t i = 0; i < COUNT(st->locals); ++i)
            if (st->locals[i] == n->var) {
                *result = st->values[i];
                return true;
            }
        return false;
    }
    if (n->kind == N_COND) {
        int64_t test;
        return value(st, n->ctrl->cond, &test, depth + 1) &&
               value(st, test ? n->ctrl->then : n->ctrl->els, result, depth + 1);
    }
    if (n->kind == N_LAND || n->kind == N_LOR) {
        int64_t test;
        if (!value(st, n->lhs, &test, depth + 1))
            return false;
        if (!!test != (n->kind == N_LOR) && !value(st, n->rhs, &test, depth + 1))
            return false;
        *result = test != 0;
        return true;
    }
    /* Only a call-site proof can resolve contextual builtins on parameters.
       Require a known operand even for constant_p. An unknown operand must
       never be assumed to select either branch. */
    if (!st->obj && n->kind == N_BUILTIN && n->lhs && !n->lhs->next) {
        Node arg = {.kind = N_INT, .ty = n->lhs->ty};
        if (!value(st, n->lhs, &arg.val, depth + 1))
            return false;
        Node op = *n;
        op.lhs = &arg;
        Constant c;
        if (!evaluate(&op, &c))
            return false;
        *result = c.i;
        return true;
    }
    bool binary_op = n->kind >= N_ADD && n->kind <= N_GE;
    if (!binary_op && n->kind != N_CAST && n->kind != N_NEG &&
        n->kind != N_NOT && n->kind != N_BITNOT)
        return false;
    Node a = {.kind = N_INT, .ty = n->lhs->ty};
    Node b = {.kind = N_INT};
    if (!value(st, n->lhs, &a.val, depth + 1))
        return false;
    if (binary_op) {
        b.ty = n->rhs->ty;
        if (!value(st, n->rhs, &b.val, depth + 1))
            return false;
    }
    Node op = {.kind = n->kind, .ty = n->ty, .lhs = &a, .rhs = &b};
    Constant c;
    if (!evaluate(&op, &c))
        return false;
    *result = c.i;
    return true;
}

static bool store(State *st, Node *n) {
    if ((n->kind != N_ASSIGN && n->kind != N_UPDATE) || n->lhs->kind != N_VAR)
        return false;
    Var *v = n->lhs->var;
    if (v->sym || v->asm_register || v->address_taken || !plain(v->ty))
        return false;
    size_t i = 0;
    while (i < COUNT(st->locals) && st->locals[i] && st->locals[i] != v)
        ++i;
    if (i == COUNT(st->locals))
        return false;
    int64_t rhs;
    if (!value(st, n->rhs, &rhs, 0))
        return false;
    if (n->kind == N_UPDATE) {
        if (!st->locals[i] || !plain(n->calc))
            return false;
        Node a = {.kind = N_INT, .ty = n->calc, .val = st->values[i]};
        Node b = {.kind = N_INT, .ty = n->rhs->ty, .val = rhs};
        Node op = {.kind = n->op, .ty = n->calc, .lhs = &a, .rhs = &b};
        Node cast = {.kind = N_CAST, .ty = v->ty, .lhs = &op};
        Constant c;
        if (!evaluate(&cast, &c))
            return false;
        rhs = c.i;
    }
    st->locals[i] = v;
    st->values[i] = rhs;
    return true;
}

static bool step(State *st, Node *s, unsigned depth) {
    if (--st->budget < 0 || depth > 16 || s->rhs)
        return false;
    switch (s->kind) {
    case N_NOP:
        return true;
    case N_EXPR:
        return store(st, s->lhs);
    case N_RETURN:
        st->returned = s->lhs;
        return st->returned != NULL;
    case N_IF: {
        int64_t test;
        if (!value(st, s->ctrl->cond, &test, 0))
            return false;
        Node *arm = test ? s->ctrl->then : s->ctrl->els;
        return !arm || step(st, arm, depth + 1);
    }
    case N_BLOCK:
        for (Node *p = s->body; p && !st->returned; p = p->next)
            if (!step(st, p, depth + 1))
                return false;
        return true;
    case N_DO: case N_FOR: {
        Control *c = s->ctrl;
        if (!c->cond || (c->init && !step(st, c->init, depth + 1)))
            return false;
        int64_t test;
        bool first = s->kind == N_DO;
        while (first || value(st, c->cond, &test, 0)) {
            if (!first && !test)
                return true;
            first = false;
            if (!step(st, s->body, depth + 1))
                return false;
            if (st->returned)
                return true;
            if (c->inc && !store(st, c->inc))
                return false;
        }
        return false;
    }
    default:
        return false;
    }
}

/* A write to a parameter in the runtime fallback must not invalidate a
   constant-only return that precedes it. Prove the guard and its result
   before cloning either path. Keep ordinary expansion on any uncertainty. */
bool constant_guard(Function *fn, Node *call) {
    Node *first = fn->body->body;
    Type *ft = fn->var->ty;
    if (!first || first->kind != N_IF || first->ctrl->cond->kind != N_BUILTIN ||
        first->ctrl->cond->builtin != BI_CONSTANT_P || fn->body->rhs ||
        !plain(ft->base) || !compatible(ft->base, call->ty))
        return false;
    State st = {.budget = 256};
    Node *arg = call->rhs;
    size_t i = 0;
    for (Param *p = ft->params; p; p = p->next) {
        if (i == COUNT(st.locals) || !arg || p->bound || !p->var ||
            p->var->address_taken || p->var->asm_register || !plain(p->var->ty) ||
            !compatible(arg->ty, p->var->ty) || !integer_argument(arg, &st.values[i]))
            return false;
        st.locals[i++] = p->var;
        arg = arg->next;
    }
    int64_t result;
    if (arg || !step(&st, first, 0) || !st.returned ||
        !value(&st, st.returned, &result, 0))
        return false;
    Node *next = call->next;
    *call = *num(result, call->ty, call->tok);
    call->next = next;
    return true;
}

Node *constant_loop(Object *obj, Function *fn) {
    Type *ft = fn->var->ty;
    if (ft->params || !plain(ft->base) || fn->has_asm || !fn->locals)
        return NULL;
    State st = {.obj = obj, .budget = 4096};
    int64_t result;
    if (!step(&st, fn->body, 0) || !st.returned || !value(&st, st.returned, &result, 0))
        return NULL;
    return num(result, ft->base, st.returned->tok);
}

/* Prove which element a direct, non-interposable lookup returns. Evaluate
   arguments in an empty state, never in the callee's parameter environment. */
static Node *lookup_item(State *st, Node *call) {
    Node *callee = call->lhs;
    if (callee->kind != N_CAST || callee->lhs->kind != N_VAR ||
        callee->lhs->ty->kind != TY_FUNC || callee->lhs->ty->oldstyle)
        return NULL;
    Var *v = callee->lhs->var;
    if (!v->sym || !v->sym->local || v->sym->weak || !v->sym->aux ||
        v->noinline || !(v->is_inline || v->always_inline))
        return NULL;
    Function *fn = v->sym->aux;
    Type *ft = fn->var->ty;
    if (ft->variadic || ft->oldstyle || !compatible(ft, callee->lhs->ty) ||
        fn->uses_va || fn->has_asm)
        return NULL;
    State args = {.obj = st->obj, .budget = 256};
    Node *a = call->rhs;
    size_t i = 0;
    for (Param *p = ft->params; p; p = p->next) {
        if (i == COUNT(st->locals) || !a || p->bound || !p->var || p->var->address_taken ||
            p->var->asm_register || !plain(p->var->ty) || !compatible(p->var->ty, a->ty) ||
            !value(&args, a, &st->values[i], 0))
            return NULL;
        st->locals[i++] = p->var;
        a = a->next;
    }
    if (a || !step(st, fn->body, 0) || !st->returned)
        return NULL;
    Node *p = st->returned;
    while (p->kind == N_CAST && p->ty->kind == TY_PTR && compatible(p->ty, p->lhs->ty))
        p = p->lhs;
    if (p->kind == N_ADDR && p->lhs->kind == N_DEREF)
        p = p->lhs->lhs;
    return p;
}

/* Called only in value contexts, never on the left side of an assignment,
   in an asm memory operand, or under address-of. */
void fold_table_member(Object *obj, Node *n) {
    if (!plain(n->ty) || !n->ty->is_const || n->lhs->kind != N_DEREF ||
        n->lhs->ty->kind != TY_STRUCT)
        return;
    State st = {.obj = obj, .budget = 1024};
    Node *p = n->lhs->lhs;
    if (p->kind == N_CALL)
        p = lookup_item(&st, p);
    int64_t result;
    if (p && element(&st, n, p, &result, 0)) {
        n->kind = N_INT;
        n->lhs = NULL;
        n->val = result;
        n->hi = 0;
    }
}
