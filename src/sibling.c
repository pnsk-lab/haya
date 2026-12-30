#include "ast.h"

/* A tail transfer must pass the outgoing arguments without retaining a
   pointer into this frame. Restrict wrappers to fixed scalar signatures
   and expressions which cannot name an automatic object's address, branch
   out of the call, or require a cleanup after evaluating the result. */
static bool plain(Type *ty) {
    if (ty->is_volatile || ty->is_atomic || ty->size > 8)
        return false;
    if (floating(ty))
        return !ilp32() && !opt.no_simd && ty->kind != TY_LDOUBLE;
    return integer(ty) || ty->kind == TY_PTR;
}

static bool argument(Node *n, int depth) {
    if (depth > 32 || !plain(n->ty))
        return false;
    if (n->kind >= N_ADD && n->kind <= N_LOR)
        return argument(n->lhs, depth + 1) && argument(n->rhs, depth + 1);
    switch (n->kind) {
    case N_CAST: case N_NEG: case N_NOT: case N_BITNOT:
        return argument(n->lhs, depth + 1);
    case N_ADDR:
        return n->lhs->kind == N_VAR && n->lhs->var->sym &&
               n->lhs->var->sym->kind == SYM_OBJECT;
    case N_VAR:
        return n->var->is_param || n->var->sym;
    case N_INT: case N_FLOAT:
        return true;
    default:
        return false;
    }
}

static bool prototype(Type *ft) {
    return !ft->oldstyle && !ft->variadic && !ft->ms_abi;
}

/* Identity forwarding also works with stack arguments. Otherwise only
   register arguments are shuffled, by the ordinary SysV call machinery.
   A guarded, non-interposable self-call can branch back to parameter
   setup while keeping the frame and the original saved registers. */
void find_sibling(Function *fn, Sibling *tail) {
    Type *caller = fn->var->ty;
    if (!opt.optimize || fn->has_asm || fn->realign || fn->uses_va ||
        !prototype(caller) || fn->body->rhs)
        return;
    for (Var *v = fn->locals; v; v = v->next)
        if (!v->is_param || v->is_vla || v->address_taken || v->asm_register ||
            !plain(v->ty) || v->align > (ilp32() ? 4 : 16))
            return;

    Node *s = fn->body->body;
    bool loop = s && s->kind == N_IF;
    if (loop) {
        Node *r = s->ctrl->then;
        if (ilp32() || !fn->var->sym->local || s->ctrl->els || r->kind != N_RETURN ||
            !argument(s->ctrl->cond, 0) || (r->lhs && !argument(r->lhs, 0)))
            return;
        s = s->next;
    }
    if (!s || s->next || (s->kind != N_RETURN &&
        !(s->kind == N_EXPR && caller->base->kind == TY_VOID)))
        return;
    Node *call = s->lhs;
    if (!call || call->kind != N_CALL || call->lhs->kind != N_CAST ||
        (call->ty->kind != TY_VOID && !plain(call->ty)) ||
        !compatible(caller->base, call->ty))
        return;
    Node *id = call->lhs->lhs;
    if (id->kind != N_VAR || id->ty->kind != TY_FUNC || !id->var->sym)
        return;
    Type *callee = call->lhs->ty->base;
    Symbol *target = id->var->sym;
    if (!prototype(callee) || !compatible(id->ty, callee) || target->is_noreturn ||
        (loop && target != fn->var->sym))
        return;

    Param *p = caller->params;
    bool forward = !loop;
    int gp = 0, fp = 0;
    for (Node *a = call->rhs; a; a = a->next) {
        if (!argument(a, 0))
            return;
        Node *v = a;
        while (v->kind == N_CAST && v->ty->kind == TY_PTR && v->lhs->ty->kind == TY_PTR)
            v = v->lhs;
        if (!p || v->kind != N_VAR || v->var != p->var || p->bound ||
            !compatible(p->ty, a->ty))
            forward = false;
        if (p) p = p->next;
        if (floating(a->ty)) fp++;
        else gp++;
    }
    if (p)
        forward = false;
    if (ilp32()) {
        /* A PLT call may need EBX to point to the caller's GOT. Only
           jump to local definitions with identical regparm placement. */
        if (!forward || !target->local || caller->regparm != callee->regparm)
            return;
    } else if (!forward && (gp > 6 || fp > 8)) {
        return;
    }
    *tail = (Sibling){call, target, forward, loop};
}
