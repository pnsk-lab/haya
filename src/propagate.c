#include "parse.h"

/* A single assignment can feed reads it dominates across branches and
   loops. For multiple assignments propagate only inside a straight-line
   sequence. Record reads and stores in execution order, then replay them
   after all writes (including on backedges) and aliases are known. */
typedef struct Fact Fact;
struct Fact {
    Node *source;
    Fact *outer;
    uint64_t bits;
    unsigned region, sequence;
    int stores;
    bool checked, multiple;
};

typedef struct {
    Fact *locals, *active;
    unsigned region, last_region, sequence;
    Vec events;
} Flow;

/* Before frame layout, an eligible automatic variable's offset indexes
   the facts for this function. Zero also excludes global register names. */
static Fact *fact(Flow *f, Var *v) {
    return v->offset > 0 && !v->sym ? &f->locals[v->offset - 1] : NULL;
}

static void walk(Flow *f, Node *n, bool statement, int depth);

static void boundary(Flow *f) {
    f->sequence++;
    if (f->events.len && f->events.data[f->events.len - 1])
        push(&f->events, NULL);
}

static void close_scope(Flow *f, Fact *mark) {
    while (f->active != mark) {
        f->active->region = 0;
        f->active = f->active->outer;
    }
    boundary(f);
}

static void scope(Flow *f, Node *n, int depth) {
    if (!n) return;
    Fact *mark = f->active;
    boundary(f);
    walk(f, n, false, depth);
    /* A branch's declarations and writes need not dominate its successor. */
    close_scope(f, mark);
}

static void write_local(Flow *f, Var *v, Node *value) {
    Fact *a = fact(f, v);
    if (!a)
        return;
    if (!value || (!a->sequence && value->kind == N_UPDATE)) {
        v->offset = 0;
        return;
    }
    if (!a->sequence) {
        a->region = f->region;
        a->outer = f->active;
        f->active = a;
        /* A parameter already has an unknown incoming value. Only the
           straight-line reads after an explicit store may use it. */
        a->multiple = v->is_param;
    } else {
        a->multiple = true;
    }
    a->sequence = f->sequence;
    a->source = value->kind == N_ASSIGN ? value->rhs : NULL;
    a->stores++;
    push(&f->events, value);
}

static void target(Flow *f, Node *n, int depth) {
    if (!n)
        return;
    if (n->kind == N_VAR)
        write_local(f, n->var, NULL);
    else
        walk(f, n, false, depth);
}

/* A literal condition can make several alternative assignments a single
   straight-line store before expression simplification. Return -1 for an
   unknown condition. Keep the evaluator temporary off the recursive stack. */
static int literal_test(Flow *f, Node *n) {
    /* The dominating store and this test must be in one straight-line
       sequence. In particular a loop backedge can change the pointer. */
    if (n->kind == N_VAR && n->ty->kind == TY_PTR) {
        Fact *a = fact(f, n->var);
        if (!a || a->sequence != f->sequence || !a->source)
            return -1;
        Node *k = fixed_result(a->source, 0);
        return k && !k->val ? 0 : -1;
    }
    if (n->kind == N_INT ||
        ((n->kind == N_NOT || n->kind == N_NEG || n->kind == N_BITNOT ||
          (n->kind == N_CAST && integer(n->ty))) && n->lhs->kind == N_INT) ||
        (n->kind >= N_ADD && n->kind <= N_LOR &&
         n->lhs->kind == N_INT && n->rhs->kind == N_INT)) {
        Constant c;
        if (evaluate(n, &c) && !c.sym)
            return c.i || c.hi;
    }
    return -1;
}

/* A goto or switch can still enter a constant-false branch. Only omit
   simple, label-free arms. Bound the scan across nested else-if chains. */
static bool closed_arm(Node *n, int *budget) {
    if (!n)
        return true;
    if (--*budget < 0)
        return false;
    if (n->kind == N_IF)
        return closed_arm(n->ctrl->then, budget) && closed_arm(n->ctrl->els, budget);
    if (n->kind == N_BLOCK) {
        for (Node *s = n->body; s; s = s->next)
            if (!closed_arm(s, budget))
                return false;
        return true;
    }
    return n->kind == N_NOP || n->kind == N_EXPR || n->kind == N_RETURN ||
           n->kind == N_GOTO || n->kind == N_BREAK || n->kind == N_CONTINUE;
}

static void walk(Flow *f, Node *n, bool statement, int depth) {
    /* Most operands have one or two children. Iterate down the last
       child and avoid a call frame for each cast or chain element. */
next:
    if (!n)
        return;
    if (++depth > 8192)
        error_tok(n->tok, "optimizer expression nesting too deep");
    if (n->kind == N_VAR) {
        Var *v = n->var;
        if (v->offset <= 0 || v->sym)
            return;
        Fact *a = &f->locals[v->offset - 1];
        if (!a->sequence)
            v->offset = 0;
        else if (a->region == f->region || a->sequence == f->sequence)
            push(&f->events, n);
        return;
    }
    if (n->kind <= N_FLOAT || n->kind == N_LABEL_ADDR)
        return;

    switch (n->kind) {
    case N_ASSIGN: case N_UPDATE:
        walk(f, n->rhs, false, depth);
        if (statement && n->lhs->kind == N_VAR &&
            (n->kind == N_ASSIGN || n->op == N_BITOR))
            write_local(f, n->lhs->var, n);
        else
            target(f, n->lhs, depth);
        return;
    case N_ADDR: case N_ZERO: case N_COPY:
        target(f, n->lhs, depth);
        walk(f, n->rhs, false, depth);
        return;
    case N_COMPOUND: case N_VLA:
        walk(f, n->lhs, false, depth);
        target(f, n->rhs, depth);
        return;
    case N_COMMA:
        walk(f, n->lhs, statement, depth);
        n = n->rhs;
        goto next;
    case N_EXPR:
        n = n->lhs;
        statement = true;
        goto next;
    case N_BLOCK: case N_STMT_EXPR: {
        Fact *mark = f->active;
        unsigned region = f->region;
        if (n->kind == N_STMT_EXPR) boundary(f);
        for (Node *s = n->body; s; s = s->next)
            walk(f, s, false, depth);
        if (n->kind == N_STMT_EXPR) {
            /* GNU statement expressions admit no external jump targets.
               A private inline return label cannot bypass an outer store. */
            close_scope(f, mark);
            f->region = region;
        }
        return;
    }
    case N_COND: case N_IF: {
        int take = n->kind == N_IF ? literal_test(f, n->ctrl->cond) : -1;
        if (take >= 0) {
            int budget = 48;
            if (closed_arm(take ? n->ctrl->els : n->ctrl->then, &budget)) {
                n = take ? n->ctrl->then : n->ctrl->els;
                statement = false;
                goto next;
            }
        }
        walk(f, n->ctrl->cond, false, depth);
        scope(f, n->ctrl->then, depth);
        scope(f, n->ctrl->els, depth);
        return;
    }
    case N_SWITCH: case N_FOR: case N_DO:
        walk(f, n->ctrl->init, false, depth);
        boundary(f);
        walk(f, n->ctrl->cond, false, depth);
        scope(f, n->body, depth);
        scope(f, n->ctrl->inc, depth);
        return;
    case N_LABEL: case N_CASE:
        /* A forward jump may have skipped any earlier initializer. */
        f->region = ++f->last_region;
        boundary(f);
        n = n->lhs;
        statement = false;
        goto next;
    case N_ASM: {
        InlineAsm *a = n->assembly;
        for (int i = 0; i < a->outputs; i++)
            target(f, a->operands[i].expr, depth);
        for (int i = a->outputs; i < a->outputs + a->inputs; i++)
            walk(f, a->operands[i].expr, false, depth);
        return;
    }
    case N_CALL: case N_BUILTIN:
        if (n->kind == N_CALL)
            walk(f, n->lhs, false, depth);
        for (Node *p = n->kind == N_CALL ? n->rhs : n->lhs; p; p = p->next)
            walk(f, p, false, depth);
        return;
    default:
        statement = false;
        if (n->rhs) {
            if (n->lhs)
                walk(f, n->lhs, false, depth);
            n = n->rhs;
        } else {
            n = n->lhs;
        }
        goto next;
    }
}

/* Keep runtime floating-point operations intact. Only simple address
   expressions can be duplicated; cap the work and space per use. */
static bool simple(Node *n, int *budget) {
    if (--*budget < 0 || floating(n->ty) || is_complex(n->ty))
        return false;
    if (n->kind >= N_ADD && n->kind <= N_LOR)
        return simple(n->lhs, budget) && simple(n->rhs, budget);
    switch (n->kind) {
    case N_INT:
        return true;
    case N_VAR:
        return !n->var->is_vla;
    case N_CAST: case N_ADDR: case N_DEREF: case N_MEMBER:
    case N_NEG: case N_NOT: case N_BITNOT:
        return simple(n->lhs, budget);
    case N_BUILTIN:
        return n->builtin == BI_OBJECT_SIZE || n->builtin == BI_CONSTANT_P;
    default:
        return false;
    }
}

/* Fixed automatic storage has a stable address even though no link-time
   relocation exists. Preserve this form for __builtin_object_size. */
static bool fixed(Node *n) {
    if (n->kind == N_CAST && n->ty->kind == TY_PTR)
        return fixed(n->lhs);
    if (n->kind == N_ADD || n->kind == N_SUB)
        return n->rhs->kind == N_INT && fixed(n->lhs);
    if (n->kind == N_ADDR)
        n = n->lhs;
    else if (n->ty->kind != TY_ARRAY)
        return false;
    while (n->kind == N_MEMBER)
        n = n->lhs;
    return n->kind == N_VAR && !n->var->is_vla;
}

static Node *constant(Function *fn, Node *src) {
    if (src->kind == N_INT)
        return src;
    /* A helper may return a known value after an observable operation.
       Keep the original store (including all effects) and substitute
       only the integer result in its later reads. */
    Node *call = src;
    while (call->kind == N_CAST)
        call = call->lhs;
    if (call->kind == N_CALL && !inline_call(fn, call))
        return NULL;
    if ((call->kind == N_MEMBER || call->kind == N_DEREF ||
         (call->kind == N_VAR && (call->var->sym || !call->var->known_zero))) &&
        call->ty->kind != TY_FUNC && call->ty->kind != TY_ARRAY)
        return NULL;
    Node *known = fixed_result(src, 0);
    if (known)
        return known;
    enum { EVAL = 256, DUPLICATE = 24 };
    int budget = EVAL;
    if (!simple(src, &budget))
        return NULL;
    Constant c;
    if (!evaluate(src, &c))
        return budget >= EVAL - DUPLICATE && src->ty->kind == TY_PTR && fixed(src) ? src : NULL;
    if (c.sym)
        return budget >= EVAL - DUPLICATE ? src : NULL;
    Node *n = num(c.i, src->ty, src->tok);
    if (int128(src->ty)) n->hi = c.hi;
    return n;
}

static Node *copy(Node *n) {
    if (n->kind == N_BUILTIN) {
        int64_t value;
        if (!fold_builtin(n, &value))
            error_tok(n->tok, "could not fold constant address component");
        return num(value, n->ty, n->tok);
    }
    Node *x = NEW(Node);
    *x = *n;
    if (n->lhs) x->lhs = copy(n->lhs);
    if (n->rhs) x->rhs = copy(n->rhs);
    x->next = NULL;
    return x;
}

/* Union the bits from every possible store. A bitwise OR update can add
   only bits from its RHS converted to the destination type. Thus the
   invariant also covers skipped, repeated and reordered updates. Publish
   after the last store, then revisit earlier copies if necessary. */
static uint64_t added_bits(Node *n) {
    if (n->lhs->var->is_param)
        return UINT64_MAX;
    /* Only a proven null pointer supplies bits. Keep the full mask for
       every other pointer, including addresses requiring relocations. */
    if (n->ty->kind == TY_PTR) {
        Node *k = n->kind == N_ASSIGN ? fixed_result(n->rhs, 0) : NULL;
        return k && !k->val ? 0 : UINT64_MAX;
    }
    if (n->kind == N_ASSIGN)
        return possible_bits(n->rhs);
    Node cast = { .kind = N_CAST, .ty = n->ty, .lhs = n->rhs };
    return possible_bits(&cast);
}

static void refine(Flow *f) {
    for (int i = 0; i < f->events.len; i++) {
        Node *n = f->events.data[i];
        if (n && (n->kind == N_ASSIGN || n->kind == N_UPDATE)) {
            Fact *a = fact(f, n->lhs->var);
            if (a)
                a->bits |= added_bits(n);
        }
    }
}

void propagate_constants(Function *fn) {
    int count = 0;
    for (Var *v = fn->locals; v; v = v->next) {
        Type *ty = v->ty;
        if ((v->is_param && !v->param_assigned) || v->address_taken || v->asm_register || v->is_vla ||
            ty->is_volatile || ty->is_atomic || (!integer(ty) && ty->kind != TY_PTR))
            continue;
        v->offset = ++count;
        v->known_zero = 0;
    }
    if (!count)
        return;
    Flow f = { .locals = ARRAY(Fact, count), .region = 1, .last_region = 1, .sequence = 1 };
    walk(&f, fn->body, false, 0);
    /* Reads in an initializer precede uses of the initialized variable,
       so a chain of copies only costs one pass through the recorded uses. */
    unsigned sequence = 1;
    bool retry = false;
    for (int i = 0; i < f.events.len; i++) {
        Node *n = f.events.data[i];
        if (!n) {
            sequence++;
            continue;
        }
        if (n->kind == N_ASSIGN || n->kind == N_UPDATE) {
            Var *v = n->lhs->var;
            if (v->offset > 0 && !v->sym) {
                Fact *a = &f.locals[v->offset - 1];
                a->sequence = sequence;
                a->checked = n->kind == N_UPDATE;
                a->source = a->checked ? NULL : n->rhs;
                a->bits |= added_bits(n);
                if (!--a->stores) {
                    v->known_zero = ~a->bits;
                    retry |= a->multiple && v->known_zero;
                    a->bits = 0;
                }
            }
            continue;
        }
        if (n->kind != N_VAR)
            continue;
        if (n->var->offset <= 0 || n->var->sym)
            continue;
        Fact *a = &f.locals[n->var->offset - 1];
        if (a->multiple && a->sequence != sequence) {
            /* All paths stored zero, even though the reaching assignment
               itself is unknown at the control-flow join. */
            if (n->var->known_zero == UINT64_MAX && integer(n->ty) && !int128(n->ty)) {
                n->kind = N_INT;
                n->val = n->hi = 0;
            }
            continue;
        }
        if (!a->checked) {
            a->source = constant(fn, a->source);
            a->checked = true;
        }
        Node *value = a->source;
        if (!value)
            continue;
        if (value->kind == N_INT) {
            n->kind = N_INT;
            n->val = value->val;
            n->hi = value->hi;
        } else {
            Node *next = n->next;
            *n = *copy(value);
            n->next = next;
        }
    }
    if (retry)
        refine(&f);
    for (Var *v = fn->locals; v; v = v->next) {
        Fact *a = fact(&f, v);
        if (retry && a && a->sequence)
            v->known_zero = ~a->bits;
        v->offset = 0;
    }
}
