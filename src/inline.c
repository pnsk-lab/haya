#include "parse.h"

/* The deferred definition belongs to its own scope and may be used by
   several callers. Check the expansion before allocating or changing any
   nodes. Count substituted arguments at *every* use, so even repeated
   parameters cannot exceed the size limit. */
enum { MAX_ARGS = 4, MAX_NODES = 24 };
typedef struct {
    Var *params[MAX_ARGS];
    Node *args[MAX_ARGS];
    int costs[MAX_ARGS];
    int count, left;
    Node *pool;
    Node *move;
} Expansion;

static bool plain(Type *ty) {
    return !ty->is_volatile && !ty->is_atomic && !int128(ty) &&
           (integer(ty) || ty->kind == TY_PTR ||
            ty->kind == TY_FLOAT || ty->kind == TY_DOUBLE);
}

static bool same_value(Type *a, Type *b) {
    return a->kind == b->kind && a->size == b->size &&
           a->is_unsigned == b->is_unsigned && plain(a) && plain(b);
}

/* Only substitute values safe to duplicate or omit, even under && or ?:.
   In particular, an access through a pointer may trap and a conversion
   involving floating point may raise a floating-point exception. */
static int argument_size(Node *n) {
    int size = 1;
    while (n->kind == N_CAST) {
        if (++size > 4 || !plain(n->ty) || floating(n->ty))
            return 0;
        n = n->lhs;
    }
    if (n->kind == N_ADDR && n->lhs->kind == N_VAR && !n->lhs->var->is_vla)
        return size + 1;
    if (!plain(n->ty) || (size > 1 && floating(n->ty)))
        return 0;
    if (n->kind == N_INT || n->kind == N_FLOAT)
        return size;
    if (n->kind == N_VAR && !n->var->sym && n->var->reg <= 0 &&
        !n->var->is_vla && plain(n->var->ty))
        return size;
    return 0;
}

static int parameter(Expansion *e, Var *v) {
    for (int i = 0; i < e->count; i++)
        if (e->params[i] == v)
            return i;
    return -1;
}

/* A chain of casts on a single argument evaluates it exactly once. In
   this case the original expression, including any effects, can be
   moved intact instead of cloning it. */
static bool cast_only(Node *n, Var *param) {
    if (n->kind != N_CAST)
        return false;
    for (int i = 0; i < MAX_NODES && n->kind == N_CAST; ++i)
        n = n->lhs;
    return n->kind == N_VAR && n->var == param;
}

/* Calls and stores are excluded, including recursive calls. Reads may
   depend on a parameter pointer, as in a short record predicate. */
static bool inspect(Expansion *e, Node *n) {
    if (--e->left < 0)
        return false;
    if (n->kind == N_DEREF) {
        Type *t = n->ty;
        return !t->is_volatile && !t->is_atomic && (plain(t) || aggregate(t)) &&
               (n->lhs->kind == N_VAR || n->lhs->kind == N_MEMBER) &&
               inspect(e, n->lhs);
    }
    if (!plain(n->ty))
        return false;
    if (n->kind >= N_ADD && n->kind <= N_LOR)
        return inspect(e, n->lhs) && inspect(e, n->rhs);
    switch (n->kind) {
    case N_INT: case N_FLOAT:
        return true;
    case N_VAR: {
        int i = parameter(e, n->var);
        if (i < 0)
            return false;
        e->left -= e->costs[i] - 1;
        return e->left >= 0;
    }
    case N_CAST: case N_NEG: case N_NOT: case N_BITNOT:
        return inspect(e, n->lhs);
    case N_MEMBER:
        return !n->field->bitfield && n->lhs->kind == N_DEREF && inspect(e, n->lhs);
    case N_COND:
        return inspect(e, n->ctrl->cond) && inspect(e, n->ctrl->then) &&
               inspect(e, n->ctrl->els);
    default:
        return false;
    }
}

static void expand(Expansion *e, Node *dst, Node *src, bool substitute) {
    if (substitute && src->kind == N_VAR) {
        src = e->args[parameter(e, src->var)];
        substitute = false;
    }
    *dst = *src;
    dst->next = NULL;
    if (src == e->move)
        return;
    if (src->kind == N_COND) {
        Control *c = dst->ctrl = NEW(Control);
        c->cond = e->pool++;
        c->then = e->pool++;
        c->els = e->pool++;
        expand(e, c->cond, src->ctrl->cond, substitute);
        expand(e, c->then, src->ctrl->then, substitute);
        expand(e, c->els, src->ctrl->els, substitute);
        return;
    }
    if (src->lhs) {
        dst->lhs = e->pool++;
        expand(e, dst->lhs, src->lhs, substitute);
    }
    if (src->rhs) {
        dst->rhs = e->pool++;
        expand(e, dst->rhs, src->rhs, substitute);
    }
}

bool inline_call(Function *fn, Node *call) {
    if (call->kind != N_CALL || call->lhs->kind != N_CAST)
        return false;
    Node *name = call->lhs->lhs;
    if (name->kind != N_VAR || name->ty->kind != TY_FUNC || name->ty->oldstyle)
        return false;
    if (name->var->noinline || name->var->always_inline)
        return false;
    Symbol *sym = name->var->sym;
    if (!sym || !sym->local || sym->weak || !sym->aux)
        return false;
    Function *callee = sym->aux;
    Type *ft = callee->var->ty;
    Node *ret = callee->body->body;
    if (callee == fn || ft->variadic || ft->oldstyle || callee->uses_va ||
        !ret || ret->kind != N_RETURN || ret->next || !ret->lhs ||
        !same_value(call->ty, ret->lhs->ty))
        return false;

    Expansion e;
    e.count = 0;
    e.move = NULL;
    Node *arg = call->rhs;
    for (Param *p = ft->params; p; p = p->next) {
        int i = e.count;
        if (i == MAX_ARGS || !arg || !p->var || p->bound ||
            p->var->address_taken || !same_value(p->var->ty, arg->ty))
            return false;
        Node *value = arg;
        int cost = argument_size(arg);
        int64_t k;
        /* Inline before the ordinary postorder fold. A pure constant
           expression costs one node per use just like a numeric literal. */
        if (!cost && integer_argument(arg, &k)) {
            value = num(k, arg->ty, arg->tok);
            cost = 1;
        }
        if (!cost) {
            if (i || p->next || !cast_only(ret->lhs, p->var))
                return false;
            e.move = arg;
            cost = 1;
        }
        e.params[i] = p->var;
        e.args[i] = value;
        e.costs[i] = cost;
        e.count++;
        arg = arg->next;
    }
    if (arg)
        return false;
    for (Var *v = callee->locals; v; v = v->next)
        if (!v->is_param)
            return false;
    e.left = MAX_NODES;
    if (!inspect(&e, ret->lhs))
        return false;

    int extra = MAX_NODES - e.left - 1;
    e.pool = extra ? ARRAY(Node, extra) : NULL;
    Node *next = call->next;
    Type *ty = call->ty;
    expand(&e, call, ret->lhs, true);
    call->next = next;
    call->ty = ty;
    return true;
}
