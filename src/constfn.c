#include "parse.h"

/* A disabled feature often has a stub taking arguments the ordinary
   expression inliner cannot duplicate, such as a page-table entry passed
   by value. Summarize these before expansion and before any of the static
   definitions have been emitted. Each candidate is analyzed at most once. */
typedef struct {
    Symbol *sym;
    Node *result;
    int saved_index;
    bool visited, known, keep_call;
    int64_t value;
} Summary;

typedef struct {
    Object *obj;
    Summary *entries;
    int count;
} Table;

/* Only integer operations are independent of the floating-point environment.
   Do not speculate about builtins that depend on the actual arguments, such
   as __builtin_constant_p. The evaluator decides which operands of a
   short-circuit operator are reached; an ordinary variable read cannot
   itself produce a constant. */
static bool integer_tree(Node *n, int depth) {
    if (depth > 64 || (!integer(n->ty) && n->ty->kind != TY_PTR))
        return false;
    /* An unreachable alternative may contain arbitrary operations,
       including a statement expression with a volatile load. Require
       the controlling expression itself to be a proven pure constant. */
    if (n->kind == N_LAND || n->kind == N_LOR || n->kind == N_COND) {
        Node *test = n->kind == N_COND ? n->ctrl->cond : n->lhs;
        Constant c;
        if (!integer_tree(test, depth + 1) || !evaluate(test, &c) || c.sym)
            return false;
        bool take = c.i || c.hi;
        if (n->kind == N_COND)
            return integer_tree(take ? n->ctrl->then : n->ctrl->els, depth + 1);
        return take == (n->kind == N_LOR) || integer_tree(n->rhs, depth + 1);
    }
    if (n->kind >= N_ADD && n->kind <= N_LOR)
        return integer_tree(n->lhs, depth + 1) && integer_tree(n->rhs, depth + 1);
    switch (n->kind) {
    case N_INT: case N_VAR: case N_DEREF:
        return true;
    case N_MEMBER:
        return !is_complex(n->lhs->ty) && n->lhs->kind != N_CAST;
    case N_NEG: case N_BITNOT: case N_NOT: case N_CAST:
        return integer_tree(n->lhs, depth + 1);
    default:
        return false;
    }
}

/* A constant guard can leave the real implementation (including asm)
   unreachable. Only follow a selected arm if it immediately returns.
   Falling off that arm would continue at the following statement. */
static Node *first_action(Node *s) {
    while (s && s->kind == N_IF) {
        Node *test = s->ctrl->cond;
        Constant c;
        if (!integer_tree(test, 0) || !evaluate(test, &c) || c.sym)
            break;
        Node *arm = c.i || c.hi ? s->ctrl->then : s->ctrl->els;
        if (arm) {
            while (arm && arm->kind == N_BLOCK)
                arm = arm->body;
            return arm && arm->kind == N_RETURN ? arm : s;
        }
        s = s->next;
    }
    return s;
}

static Node *candidate(Object *obj, Var *v) {
    Symbol *sym = v->sym;
    if (sym->weak || !sym->aux || (!sym->local && !(opt.kernel && v->external_def)))
        return NULL;
    Function *fn = sym->aux;
    Type *ft = fn->var->ty;
    Type *ty = ft->base;
    /* The static kernel model also permits a strong definition of a
       public integer stub to feed callers in this translation unit. Keep
       non-inline and externally visible bodies out of the loop evaluator. */
    bool private_inline = sym->local && (v->is_inline || v->always_inline);
    if (ft->variadic || ft->oldstyle || fn->uses_va || fn->body->rhs ||
        (ty->kind != TY_VOID && (v->noinline ||
         (!private_inline && (!opt.kernel || !integer(ty))) ||
         (!integer(ty) && ty->kind != TY_PTR) || int128(ty))))
        return NULL;
    for (Param *p = ft->params; p; p = p->next)
        if (!p->var || p->bound || p->var->ty->is_volatile || p->var->ty->is_atomic)
            return NULL;
    Node *stmt = first_action(fn->body->body);
    /* Empty functions require no inlining, even when their definition is
       retained out of line. In the static kernel model a strong definition
       is also non-interposable within this translation unit. */
    if (ty->kind == TY_VOID) {
        if (!stmt || (stmt->kind == N_NOP && !stmt->next) ||
            (stmt->kind == N_RETURN && !stmt->lhs))
            return fn->body;
        if (((stmt->kind == N_EXPR && !stmt->next) || stmt->kind == N_RETURN) && stmt->lhs &&
            stmt->lhs->ty->kind == TY_VOID)
            return stmt->lhs;
        return NULL;
    }
    if (!stmt || stmt->kind != N_RETURN || !stmt->lhs)
        return private_inline ? constant_loop(obj, fn) : NULL;
    return stmt->lhs;
}

/* Keep calls, updates, volatile reads, arithmetic that might fault, and
   all floating conversions. Taking a member address does not read the
   member, but its base can itself have side effects. */
static bool discardable(Node *n, int depth) {
    if (depth > 16 || n->ty->is_volatile || n->ty->is_atomic)
        return false;
    switch (n->kind) {
    case N_VAR: case N_INT:
        return true;
    case N_CAST:
        return !floating(n->ty) && !is_complex(n->ty) &&
               !floating(n->lhs->ty) && !is_complex(n->lhs->ty) &&
               discardable(n->lhs, depth + 1);
    case N_MEMBER:
    case N_DEREF:
        return aggregate(n->ty) && discardable(n->lhs, depth + 1);
    case N_ADDR:
        n = n->lhs;
        while (n->kind == N_MEMBER)
            n = n->lhs;
        return n->kind == N_VAR || (n->kind == N_DEREF && discardable(n->lhs, depth + 1));
    default:
        return false;
    }
}

static void walk(Table *t, Node *list, int depth);

static void analyze(Table *t, Summary *s, int depth) {
    if (s->visited || depth > 256)
        return;
    s->visited = true;  /* A recursive edge cannot use a pending proof. */
    if (s->result->kind == N_BLOCK) {
        s->known = true;
        return;
    }
    walk(t, s->result, depth + 1);
    if (s->result->ty->kind == TY_VOID) {
        s->known = s->result->kind == N_NOP;
        return;
    }
    /* A cast-only helper can build a pointer sentinel from an integer.
       Use the same guarded substitution as the expression optimizer. */
    Node *base = s->result;
    while (base->kind == N_CAST)
        base = base->lhs;
    if (base->kind == N_CALL)
        inline_call(NULL, base);
    Constant c;
    if (integer_tree(s->result, 0) && evaluate(s->result, &c) && !c.sym) {
        s->known = true;
        s->value = c.i;
    } else if (base->kind == N_COMMA) {
        /* A stub can return a constant while evaluating an argument with
           effects. Preserve the full call and only propagate its value. */
        Node *v = fixed_result(s->result, 0);
        if (v) {
            s->known = s->keep_call = true;
            s->value = v->val;
        }
    }
}

static void replace_call(Table *t, Node *call, int depth) {
    Node *callee = call->lhs;
    if (callee->kind != N_CAST || callee->lhs->kind != N_VAR ||
        callee->lhs->ty->kind != TY_FUNC || callee->lhs->ty->oldstyle ||
        (call->ty->kind != TY_VOID && callee->lhs->var->noinline))
        return;
    Symbol *sym = callee->lhs->var->sym;
    if (!sym || (unsigned)sym->index >= (unsigned)t->count)
        return;
    Summary *s = &t->entries[sym->index];
    if (s->sym != sym || !compatible(call->ty, s->result->ty))
        return;
    analyze(t, s, depth);
    if (!s->known)
        return;

    if (s->keep_call) {
        Node *before = NEW(Node);
        *before = *call;
        before->next = NULL;
        Node *value = num(s->value, call->ty, call->tok);
        Node *next = call->next;
        *call = *comma(before, value, call->tok);
        call->next = next;
        return;
    }

    int count = 0;
    for (Node *arg = call->rhs; arg; arg = arg->next)
        if (++count > 64 || (aggregate(arg->ty) && !discardable(arg, 0)))
            return;
    Node *effects = NULL;
    for (Node *arg = call->rhs, *next; arg; arg = next) {
        next = arg->next;
        if (!discardable(arg, 0)) {
            arg->next = NULL;
            effects = comma(effects, arg, call->tok);
        }
    }
    Node *value = call->ty->kind == TY_VOID ? node(N_NOP, ty_void, call->tok) :
                                             num(s->value, call->ty, call->tok);
    Node *next = call->next;
    *call = *comma(effects, value, call->tok);
    call->next = next;
}

static void walk(Table *t, Node *list, int depth) {
    if (depth > 256)
        return;
    for (Node *n = list; n; n = n->next) {
        if (n->kind == N_BUILTIN &&
            (n->builtin == BI_CONSTANT_P || n->builtin == BI_OBJECT_SIZE))
            continue;
        if (n->lhs) walk(t, n->lhs, depth + 1);
        if (n->rhs) walk(t, n->rhs, depth + 1);
        if (n->kind == N_CAST || n->kind == N_NEG || n->kind == N_BITNOT ||
            n->kind == N_NOT || (n->kind >= N_ADD && n->kind <= N_LOR)) {
            if (n->lhs->kind == N_MEMBER)
                fold_table_member(t->obj, n->lhs);
            if (n->rhs && n->rhs->kind == N_MEMBER)
                fold_table_member(t->obj, n->rhs);
        }
        if (n->kind == N_CALL) {
            replace_call(t, n, depth);
        } else if (n->kind == N_BLOCK || n->kind == N_STMT_EXPR) {
            walk(t, n->body, depth + 1);
        } else if (n->kind == N_COND || (n->kind >= N_IF && n->kind <= N_SWITCH)) {
            Control *c = n->ctrl;
            walk(t, c->init, depth + 1);
            walk(t, c->cond, depth + 1);
            walk(t, c->then, depth + 1);
            walk(t, c->els, depth + 1);
            walk(t, c->inc, depth + 1);
            walk(t, n->body, depth + 1);
        } else if (n->kind == N_ASM) {
            InlineAsm *a = n->assembly;
            for (int i = 0; i < a->outputs + a->inputs; i++)
                walk(t, a->operands[i].expr, depth + 1);
        }
    }
}

void constant_functions(Object *obj, Vec *deferred) {
    Table t = {.obj = obj};
    bool any = false;
    for (int i = 0; i < deferred->len; i++) {
        Var *v = deferred->data[i];
        Type *ret = v->ty->base;
        if (v->sym->local && (v->is_inline || v->always_inline) &&
            ret->kind == TY_PTR && ret->base->kind == TY_STRUCT && ret->base->is_const)
            any = true;
        Node *result = candidate(obj, v);
        if (!result)
            continue;
        if (!t.entries)
            t.entries = ARRAY(Summary, deferred->len);
        Summary *s = &t.entries[t.count];
        s->saved_index = v->sym->index;
        v->sym->index = t.count++;
        s->sym = v->sym;
        s->result = result;
    }
    for (int i = 0; i < t.count; i++) {
        analyze(&t, &t.entries[i], 0);
        any |= t.entries[i].known;
    }
    for (int i = 0; any && i < deferred->len; i++) {
        Var *v = deferred->data[i];
        Function *fn = v->sym->aux;
        if (fn)
            walk(&t, fn->body, 0);
    }
    for (int i = 0; i < t.count; i++)
        t.entries[i].sym->index = t.entries[i].saved_index;
}
