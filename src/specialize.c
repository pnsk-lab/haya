#include "parse.h"

/* Only use a parameter value when every call is visible and agrees. Keep
   the signature and all argument evaluations intact. The optimizer can
   then simplify the callee, including its conditional returns. */
typedef struct {
    Var *var;
    Vec reads;
    int64_t value;
    bool known, blocked;
} Input;

typedef struct {
    Symbol *sym;
    Input *args;
    int count, previous;
    bool escaped;
    char *caller_section;
} Target;

typedef struct {
    Map names;
    Target *targets;
    int count;
    bool failed;
} Program;

typedef struct {
    Program *program;
    Target *self;
    Var *caller;
    Input *inputs;
    int count;
    bool jumped;
} Scan;

static bool eligible(Var *v) {
    return v && !v->sym && !v->address_taken && !v->asm_register &&
           integer(v->ty) && !int128(v->ty) && !v->ty->is_volatile && !v->ty->is_atomic;
}

/* Reject expressions involving a floating environment, relocations or a
   contextual builtin such as __builtin_constant_p. */
static bool literal(Node *n, int depth) {
    if (depth > 16 || !integer(n->ty) || int128(n->ty))
        return false;
    if (n->kind == N_INT)
        return true;
    if (n->kind == N_CAST || n->kind == N_NEG || n->kind == N_NOT || n->kind == N_BITNOT)
        return literal(n->lhs, depth + 1);
    return n->kind >= N_ADD && n->kind <= N_LOR &&
           literal(n->lhs, depth + 1) && literal(n->rhs, depth + 1);
}

bool integer_argument(Node *n, int64_t *value) {
    Constant c;
    if (!literal(n, 0) || !evaluate(n, &c))
        return false;
    *value = c.i;
    return true;
}

static Target *target(Program *p, Symbol *sym) {
    return sym && (unsigned)sym->index < (unsigned)p->count &&
           p->targets[sym->index].sym == sym ? &p->targets[sym->index] : NULL;
}

static bool part(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static void assembly(Program *p, char *s) {
    while (*s) {
        if (!part(*s)) {
            s++;
            continue;
        }
        char *start = s;
        while (part(*s)) s++;
        Target *t = map_getn(&p->names, start, s - start);
        if (t) t->escaped = true;
    }
}

static void call(Scan *scan, Target *t, Node *n) {
    Node *callee = n->lhs->lhs;
    Function *fn = t->sym->aux;
    if (t == scan->self || callee->ty->oldstyle ||
        !compatible(fn->var->ty, callee->ty)) {
        t->escaped = true;
        return;
    }
    /* A private parameterless helper has no wider lifetime than a sole
       direct caller. An always_inline caller can itself migrate into an
       unrelated section. Never infer placement through such a call. */
    if (!t->count) {
        char *section = scan->caller->sym->section_name;
        if (t->caller_section || !section || strchr(section, ',') || scan->caller->always_inline)
            t->escaped = true;
        else
            t->caller_section = section;
    }
    int i = 0;
    Node *a = n->rhs;
    while (a && i < t->count) {
        Input *arg = &t->args[i++];
        if (arg->var && !arg->blocked) {
            int64_t k;
            if (!compatible(a->ty, arg->var->ty) || !integer_argument(a, &k) ||
                (arg->known && k != arg->value))
                arg->blocked = true;
            else {
                arg->known = true;
                arg->value = k;
            }
        }
        a = a->next;
    }
    if (a || i != t->count)
        t->escaped = true;
}

static void replace(Input *in) {
    if (!in->known || in->blocked)
        return;
    for (int i = 0; i < in->reads.len; i++) {
        Node *n = in->reads.data[i];
        n->kind = N_INT;
        n->val = in->value;
        n->hi = 0;
    }
}

/* For local analysis a constant-false test cannot execute a following
   assignment. Do not disregard labels or case targets inside a branch. */
static bool disabled(Node *test, Node *arm) {
    while (test->kind == N_LAND)
        test = test->lhs;
    int64_t k;
    if (!integer_argument(test, &k) || k)
        return false;
    if (!arm) return true;
    if (arm->kind != N_BLOCK)
        return arm->kind == N_EXPR;
    for (Node *s = arm->body; s; s = s->next)
        if (s->kind != N_EXPR)
            return false;
    return true;
}

static void visit(Scan *s, Node *n, bool blocked, int depth) {
    if (!n) return;
    if (++depth > 4096) {
        s->program->failed = true;
        return;
    }
    bool local = !s->self;
    if (n->kind == N_VAR) {
        Var *v = n->var;
        if (!local) {
            Target *t = target(s->program, v->sym);
            if (t) t->escaped = true;
        }
        if (!v->sym && v->offset > 0 && v->offset <= s->count) {
            Input *in = &s->inputs[v->offset - 1];
            if (in->var != v) return;
            if (blocked)
                in->blocked = true;
            else if (!in->blocked)
                push(&in->reads, n);
        }
        return;
    }
    if (n->kind == N_GOTO || n->kind == N_INDIRECT_GOTO)
        s->jumped = true;
    if (n->kind == N_CALL && !local && !blocked && n->lhs->kind == N_CAST &&
        n->lhs->lhs->kind == N_VAR && n->lhs->lhs->ty->kind == TY_FUNC) {
        Target *t = target(s->program, n->lhs->lhs->var->sym);
        if (t) call(s, t, n);
    } else {
        bool write = n->kind == N_ASSIGN || n->kind == N_UPDATE || n->kind == N_ADDR ||
                     n->kind == N_ZERO || n->kind == N_COPY;
        for (Node *v = n->lhs; v; v = v->next)
            visit(s, v, blocked || write, depth);
    }
    for (Node *v = n->rhs; v; v = v->next)
        visit(s, v, blocked, depth);
    if (n->kind == N_ASM) {
        InlineAsm *a = n->assembly;
        if (!local)
            assembly(s->program, a->text);
        s->jumped = true; /* raw assembly can also transfer control */
        for (int i = 0; i < a->inputs + a->outputs; i++)
            visit(s, a->operands[i].expr, true, depth);
    } else if (n->kind == N_BLOCK || n->kind == N_STMT_EXPR) {
        for (Node *p = n->body; p; p = p->next)
            visit(s, p, blocked, depth);
    } else if (n->kind == N_COND || (n->kind >= N_IF && n->kind <= N_SWITCH)) {
        Control *c = n->ctrl;
        visit(s, c->init, blocked, depth);
        visit(s, c->cond, blocked, depth);
        if (!local || n->kind != N_IF || !disabled(c->cond, c->then))
            visit(s, c->then, blocked, depth);
        visit(s, c->els, blocked, depth);
        visit(s, c->inc, blocked, depth);
        visit(s, n->body, blocked, depth);
    }
}

static Var *initializer_target(Node *s, bool clear, int64_t *value) {
    if (s->kind != N_EXPR || !s->lhs)
        return NULL;
    Node *n = s->lhs;
    if (clear ? n->kind != N_UPDATE || n->op != N_BITAND : n->kind != N_ASSIGN)
        return NULL;
    if (n->lhs->kind != N_VAR || !eligible(n->lhs->var) ||
        !integer_argument(n->rhs, value) || (clear && *value))
        return NULL;
    return n->lhs->var;
}

/* Top-level x &= 0 clears a feature flag independent of its initial value.
   Stop recording new facts after the first possible forward transfer. A
   subsequent store, address escape or asm operand disqualifies a value. */
static bool locals(Program *p, Function *fn, bool clear) {
    int count = 0;
    int64_t value;
    for (Node *s = fn->body->body; s; s = s->next)
        if (initializer_target(s, clear, &value))
            count++;
    if (!count)
        return false;
    Scan scan = { .program = p, .inputs = ARRAY(Input, count) };
    for (Node *s = fn->body->body; s; s = s->next) {
        visit(&scan, s, false, 0);
        Var *v = scan.jumped ? NULL : initializer_target(s, clear, &value);
        if (v && !v->offset) {
            Input *in = &scan.inputs[scan.count++];
            in->var = v;
            in->known = true;
            in->value = value;
            v->offset = scan.count;
        }
    }
    for (int i = 0; i < scan.count; i++) {
        Input *a = &scan.inputs[i];
        if (!p->failed) replace(a);
        a->var->offset = 0;
    }
    return scan.count != 0;
}

void specialize_calls(Object *obj, Vec *deferred) {
    if (obj->sec[SEC_TEXT].buf.len)
        return; /* a caller was already emitted */
    Program p = { .targets = ARRAY(Target, deferred->len) };
    for (int i = 0; i < deferred->len; i++) {
        Var *v = deferred->data[i];
        Symbol *sym = v->sym;
        if (!sym->local || sym->weak || sym->alias || sym->referenced || !sym->aux ||
            sym->asm_referenced || v->keep || v->always_inline || v->noinline ||
            strcmp(v->name, sym->name))
            continue;
        /* Only identifiers recognized by the asm token scanner can be
           ruled out as textual references. */
        const char *name = sym->name;
        while (part(*name)) name++;
        if (*name) continue;
        Function *fn = sym->aux;
        Type *ft = fn->var->ty;
        if (ft->oldstyle || ft->variadic) continue;
        int count = 0;
        bool any = false;
        for (Param *q = ft->params; q; q = q->next) {
            count++;
            if (eligible(q->var)) any = true;
        }
        if (!any && (count || sym->section_name || v->is_inline || fn->has_asm ||
                     fn->label_list.len))
            continue;
        Target *t = &p.targets[p.count++];
        t->sym = sym;
        t->previous = sym->index;
        sym->index = p.count - 1;
        map_set(&p.names, sym->name, t);
        if (count) t->args = ARRAY(Input, count);
        for (Param *q = ft->params; q; q = q->next) {
            Input *arg = &t->args[t->count++];
            if (eligible(q->var))
                arg->var = q->var;
        }
    }
    for (int i = 0; i < obj->file_asm.len; i++)
        assembly(&p, obj->file_asm.data[i]);
    for (int i = 0; i < deferred->len && !p.failed; i++) {
        Var *v = deferred->data[i];
        Function *fn = v->sym->aux;
        if (!fn) continue;
        if (locals(&p, fn, true))
            locals(&p, fn, false);
        Target dummy = {0};
        Target *t = target(&p, v->sym);
        if (!t) t = &dummy;
        Scan scan = { .program = &p, .self = t, .caller = v,
                      .inputs = t->args, .count = t->count };
        for (int k = 0; k < t->count; k++)
            if (t->args[k].var) t->args[k].var->offset = k + 1;
        visit(&scan, fn->body, false, 0);
        for (int k = 0; k < t->count; k++)
            if (t->args[k].var) t->args[k].var->offset = 0;
    }
    for (int i = 0; i < p.count; i++) {
        Target *t = &p.targets[i];
        t->sym->index = t->previous;
        if (p.failed || t->escaped) continue;
        if (t->caller_section) {
            Function *fn = t->sym->aux;
            fn->caller_section = t->caller_section;
        }
        for (int k = 0; k < t->count; k++)
            replace(&t->args[k]);
    }
}
