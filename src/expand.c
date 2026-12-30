#include "parse.h"

/* GNU always_inline definitions are templates, including when a real copy
   must also be emitted. Keep their bindings immutable and give each call
   fresh locals, switch arms, jump targets and asm operands. */
enum { MAX_EXPANDED = 1000000, MAX_INLINE_DEPTH = 128, MAX_TREE_DEPTH = 8192 };

typedef struct {
    const void *source;
    void *copy;
    Node *constant;
    Vec uses;
} BindingCopy;

typedef struct {
    Map objects;
    Vec returns;
    int *budget;
    bool dynamic, inlining, actual, unevaluated;
} Clone;

typedef struct Frame Frame;
struct Frame {
    Frame *outer;
    Function *caller;
    Function *source;    /* current function being expanded */
    int *budget;
    Node *guard;         /* enclosing if while expanding its condition */
};

static BindingCopy *find(Clone *c, const void *source) {
    return map_getn(&c->objects, (const char *)&source, sizeof(source));
}

static BindingCopy *remember(Clone *c, const void *source, void *copy) {
    BindingCopy *b = NEW(BindingCopy);
    b->source = source;
    b->copy = copy;
    map_setn(&c->objects, (const char *)&b->source, sizeof(b->source), b);
    return b;
}

static Label *label_copy(Clone *c, Label *old) {
    BindingCopy *b = find(c, old);
    if (b)
        return b->copy;
    Label *l = NEW(Label);
    l->tok = old->tok;
    l->defined = old->defined;
    if (old->sym && old->sym->referenced) {
        /* A static initializer records the original label's identity. */
        if (c->inlining)
            error_tok(old->tok, "cannot inline a function with a static label address");
        l->sym = old->sym;
    }
    remember(c, old, l);
    return l;
}

static Node *copy_node(Clone *c, Node *n, int depth);

static Node *copy_list(Clone *c, Node *list, int depth) {
    Node *head = NULL;
    Node **tail = &head;
    for (Node *n = list; n; n = n->next) {
        *tail = copy_node(c, n, depth);
        tail = &(*tail)->next;
    }
    return head;
}

static InlineAsm *copy_asm(Clone *c, InlineAsm *a, int depth) {
    InlineAsm *out = NEW(InlineAsm);
    *out = *a;
    int count = a->outputs + a->inputs;
    if (count) {
        out->operands = ARRAY(AsmOperand, count);
        for (int i = 0; i < count; i++) {
            out->operands[i] = a->operands[i];
            out->operands[i].expr = copy_node(c, a->operands[i].expr, depth);
        }
    }
    if (a->nlabels) {
        out->labels = ARRAY(AsmTarget, a->nlabels);
        for (int i = 0; i < a->nlabels; i++) {
            out->labels[i].name = a->labels[i].name;
            out->labels[i].label = label_copy(c, a->labels[i].label);
        }
    }
    return out;
}

/* A switch has two views of its cases: lexical order in the body and
   sorted ranges for dispatch. Rebuild the latter from the copied body. */
static void copy_control(Clone *c, Node *dst, Node *src, int depth) {
    Control *a = src->ctrl;
    Control *b = dst->ctrl = NEW(Control);
    b->init = copy_node(c, a->init, depth);
    b->cond = copy_node(c, a->cond, depth);
    b->then = copy_node(c, a->then, depth);
    b->els = copy_node(c, a->els, depth);
    b->inc = copy_node(c, a->inc, depth);
    dst->body = copy_node(c, src->body, depth);
    if (src->kind == N_SWITCH) {
        Node **tail = &b->cases;
        for (Node *s = a->cases; s; s = s->arm->next) {
            *tail = find(c, s)->copy;
            tail = &(*tail)->arm->next;
        }
        if (a->defcase)
            b->defcase = find(c, a->defcase)->copy;
    }
}

/* Global register bindings (e.g. the kernel's stack pointer) have no
   symbol, but they also have no automatic storage in the callee. */
static bool external_object(Var *v) {
    return v->sym || (v->is_register && v->asm_register && v->reg);
}

static Node *copy_node(Clone *c, Node *n, int depth) {
    if (!n)
        return NULL;
    if (++depth > MAX_TREE_DEPTH || --*c->budget < 0)
        error_tok(n->tok, "always_inline expansion too large");
    Node *out = NEW(Node);
    *out = *n;
    out->next = NULL;
    switch (n->kind) {
    case N_VAR:
    case N_VLA:
        if (!external_object(n->var) && !c->actual) {
            BindingCopy *b = find(c, n->var);
            if (!b)
                error_tok(n->tok, "invalid local in always_inline function");
            out->var = b->copy;
            if (b->constant)
                push(&b->uses, out);
        }
        if (n->kind == N_VLA)
            c->dynamic = true;
        break;
    case N_ALLOCA:
        c->dynamic = true;
        break;
    case N_RETURN:
        push(&c->returns, out);
        break;
    case N_LABEL: case N_GOTO: case N_LABEL_ADDR:
        out->label = label_copy(c, n->label);
        break;
    case N_CASE:
        out->arm = NEW(Case);
        out->arm->lo = n->arm->lo;
        out->arm->hi = n->arm->hi;
        out->arm->target = label_copy(c, n->arm->target);
        remember(c, n, out);
        break;
    case N_ASM:
        out->assembly = copy_asm(c, n->assembly, depth);
        break;
    case N_BLOCK: case N_STMT_EXPR:
        out->body = copy_list(c, n->body, depth);
        break;
    case N_IF: case N_COND: case N_FOR: case N_DO: case N_SWITCH:
        copy_control(c, out, n, depth);
        break;
    case N_ASSIGN: case N_UPDATE: case N_ADDR: case N_ZERO: case N_COPY:
        if (!c->actual && !c->unevaluated && n->lhs->kind == N_VAR &&
            !external_object(n->lhs->var))
            find(c, n->lhs->var)->constant = NULL;
        break;
    default:
        break;
    }
    if (n->kind == N_BUILTIN) {
        bool old = c->unevaluated;
        if (n->builtin == BI_CONSTANT_P || n->builtin == BI_OBJECT_SIZE)
            c->unevaluated = true;
        out->lhs = copy_list(c, n->lhs, depth);
        c->unevaluated = old;
    } else {
        out->lhs = copy_node(c, n->lhs, depth);
    }
    out->rhs = n->kind == N_CALL ? copy_list(c, n->rhs, depth) : copy_node(c, n->rhs, depth);
    return out;
}

static void copy_locals(Clone *c, Function *fn) {
    for (Var *v = fn->locals; v; v = v->next) {
        Var *local = NEW(Var);
        *local = *v;
        local->reg = local->offset = 0;
        local->shared = NULL;
        local->next = NULL;
        remember(c, v, local);
    }
}

static void install_locals(Clone *c, Function *dest, Function *src, int depth) {
    /* Argument calls are expanded before their callee. Use tree depth
       rather than the expansion call stack to handle f(x, f(y, z)). */
    struct HomeScope *space = depth ? NEW(struct HomeScope) : NULL;
    if (space)
        space->level = 2 * depth + 1;
    Var **tail = &dest->locals;
    Var *previous = *tail;
    for (Var *v = src->locals; v; v = v->next) {
        BindingCopy *b = find(c, v);
        if (b->constant)
            continue;
        Var *local = b->copy;
        if (space) {
            local->is_param = false;
            local->space = space;
        }
        *tail = local;
        tail = &local->next;
    }
    *tail = previous;
    dest->has_asm |= src->has_asm;
}

Function *clone_function(Function *fn) {
    int budget = MAX_EXPANDED;
    Clone c = { .budget = &budget };
    Function *copy = NEW(Function);
    copy->var = NEW(Var);
    *copy->var = *fn->var;
    copy->var->ty = copy_type(fn->var->ty);
    copy->uses_va = fn->uses_va;
    copy->func_name = fn->func_name;
    copy_locals(&c, fn);
    install_locals(&c, copy, fn, 0);
    Param **tail = &copy->var->ty->params;
    for (Param *p = fn->var->ty->params; p; p = p->next) {
        *tail = NEW(Param);
        **tail = *p;
        if (p->var)
            (*tail)->var = find(&c, p->var)->copy;
        tail = &(*tail)->next;
    }
    *tail = NULL;
    copy->body = copy_node(&c, fn->body, 0);
    return copy;
}

/* Only duplicate expressions made of constants and static addresses.
   Reject floating conversions (rounding and exceptions), and do not turn
   a dynamic initializer or a volatile access into a repeated expression. */
static bool constant_tree(Node *n, int depth) {
    if (depth > 64 || floating(n->ty) || is_complex(n->ty))
        return false;
    if (n->kind >= N_ADD && n->kind <= N_LOR)
        return constant_tree(n->lhs, depth + 1) && constant_tree(n->rhs, depth + 1);
    switch (n->kind) {
    case N_INT:
        return true;
    case N_VAR:
        return n->var->sym != NULL;
    case N_ADDR: case N_MEMBER: case N_DEREF:
    case N_CAST: case N_NEG: case N_BITNOT: case N_NOT:
        return constant_tree(n->lhs, depth + 1);
    case N_COND:
        return constant_tree(n->ctrl->cond, depth + 1) &&
               constant_tree(n->ctrl->then, depth + 1) &&
               constant_tree(n->ctrl->els, depth + 1);
    default:
        return false;
    }
}

/* A fixed local array or address is stable for the duration of a call.
   Keep it visible to __builtin_object_size without reading the object. */
static bool fixed_address(Node *n, int depth) {
    if (depth > 64)
        return false;
    if (n->kind == N_CAST && n->ty->kind == TY_PTR)
        return fixed_address(n->lhs, depth + 1);
    if (n->kind == N_ADD || n->kind == N_SUB) {
        Constant c;
        return fixed_address(n->lhs, depth + 1) && constant_tree(n->rhs, 0) &&
               evaluate(n->rhs, &c) && !c.sym;
    }
    if (n->kind == N_ADDR)
        n = n->lhs;
    else if (n->ty->kind != TY_ARRAY)
        return false;
    while (n->kind == N_MEMBER)
        n = n->lhs;
    if (n->kind == N_DEREF)
        return fixed_address(n->lhs, depth + 1);
    return n->kind == N_VAR && !n->var->is_vla;
}

static Node *argument_constant(Var *v, Node *arg) {
    Type *ty = v->ty;
    if (ty->is_volatile || ty->is_atomic)
        return NULL;
    if (ty->kind == TY_PTR && fixed_address(arg, 0))
        return arg;
    if (!(integer(ty) || ty->kind == TY_PTR) || !constant_tree(arg, 0))
        return NULL;
    Constant value;
    if (!evaluate(arg, &value))
        return NULL;
    /* Retain the original tree for symbol + addend relocations. */
    if (value.sym)
        return arg;
    Node *result = num(value.i, ty, arg->tok);
    if (int128(ty))
        result->hi = value.hi;
    return result;
}

static Node *expression_stmt(Node *expr) {
    Node *s = node(N_EXPR, ty_void, expr->tok);
    s->lhs = expr;
    return s;
}

static Var *temporary(Function *fn, Type *ty, Token *where) {
    Var *v = NEW(Var);
    v->ty = ty;
    v->align = ty->align;
    v->tok = where;
    v->next = fn->locals;
    fn->locals = v;
    return v;
}

/* A first, output-only asm may replace its own parameter, as in
   asm("..." : "=r"(p) : "i"(p)). The sole input sees the incoming
   argument. All later uses of p must still name its writable local. */
static bool asm_input(Node *first, Var *v, Node *arg) {
    while (first && first->kind == N_RETAIN)
        first = first->next;
    if (!first || first->kind != N_ASM)
        return false;
    InlineAsm *a = first->assembly;
    if (a->is_goto || a->outputs != 1 || a->inputs != 1)
        return false;
    AsmOperand *out = &a->operands[0], *in = &a->operands[1];
    if (out->constraint[0] != '=' || !strchr(in->constraint, 'i') ||
        out->expr->kind != N_VAR || out->expr->var != v ||
        in->expr->kind != N_VAR || in->expr->var != v)
        return false;
    if (v->ty->is_volatile || v->ty->is_atomic)
        return false;
    in->expr = arg;
    return true;
}

/* References are recorded until the complete body has been checked for
   writes. Every other parameter gets a single assignment, even if unused. */
static Node **bind_arguments(Clone *c, Param *p, Node *arg, Node *first, Node **tail) {
    Clone actual = { .budget = c->budget, .actual = true };
    for (; p; p = p->next) {
        BindingCopy *b = find(c, p->var);
        Node *next = arg->next;
        arg->next = NULL;
        if (b->constant) {
            for (int i = 0; i < b->uses.len; i++) {
                Node *use = b->uses.data[i];
                Node *after = use->next;
                *use = *copy_node(&actual, b->constant, 0);
                use->next = after;
            }
        } else if (!asm_input(first, b->copy, arg)) {
            Node *lhs = ref_var(b->copy, arg->tok);
            *tail = expression_stmt(assignment(lhs, arg, arg->tok, true));
            tail = &(*tail)->next;
        }
        arg = next;
    }
    return tail;
}

static void walk(Frame *frame, Node *list, int depth);

/* Returns inside loops, switches and GNU statement expressions all leave
   the same private statement expression. The result lives in the caller. */
static void lower_returns(Clone *c, Function *fn, Node *expr, Node *body) {
    Token *t = expr->tok;
    Var *result = expr->ty->kind == TY_VOID ? NULL : temporary(fn, unqualified(expr->ty), t);
    Label *done = NEW(Label);
    done->defined = true;
    done->tok = t;
    for (int i = 0; i < c->returns.len; i++) {
        Node *ret = c->returns.data[i];
        Node *value = ret->lhs;
        Node *jump = node(N_GOTO, ty_void, ret->tok);
        jump->label = done;
        ret->kind = N_BLOCK;
        ret->lhs = NULL;
        if (value) {
            if (result)
                value = assignment(ref_var(result, ret->tok), value, ret->tok, true);
            ret->body = expression_stmt(value);
            ret->body->next = jump;
        } else {
            ret->body = jump;
        }
    }
    Node *end = body->next = node(N_LABEL, ty_void, t);
    end->label = done;
    end->lhs = node(N_NOP, ty_void, t);
    if (result)
        end->next = expression_stmt(ref_var(result, t));
}

/* An inlined guard often has the form
       if (bad) return false; enable(); return true;
   Keep the successful and unsuccessful paths distinct through the caller.
   Besides avoiding a boolean temporary this lets tools verify that state
   changed on success is restored before leaving the function. */
static bool inline_guard(Node *owner, Node *call, Clone *c, Node *prefix, Node *body) {
    if (!owner || owner->kind != N_IF || call->ty->kind != TY_BOOL ||
        c->returns.len != 2 || c->dynamic || body->rhs || !opt.optimize)
        return false;
    Node *test = owner->ctrl->cond;
    bool invert = false;
    while (test->kind == N_NOT || (test->kind == N_CAST && integer(test->ty))) {
        if (test->kind == N_NOT) invert = !invert;
        test = test->lhs;
    }
    if (test != call) return false;

    Node *gate = body->body;
    while (gate && gate->kind == N_RETAIN)
        gate = gate->next;
    if (!gate || gate->kind != N_IF || gate->ctrl->els || !gate->next)
        return false;
    Node *early = gate->ctrl->then;
    if (!early) return false;
    if (early->kind == N_BLOCK && !early->rhs && early->body && !early->body->next)
        early = early->body;
    Node **last = &gate->next;
    while ((*last)->next)
        last = &(*last)->next;
    Constant a, b;
    if (early->kind != N_RETURN || (*last)->kind != N_RETURN ||
        !evaluate(early->lhs, &a) || !evaluate((*last)->lhs, &b) ||
        a.sym || b.sym || (a.i != 0) == (b.i != 0))
        return false;

    /* The early return directly selects one arm. The other arm runs only
       after the remaining statements of the callee, in their own scope. */
    bool yes = (a.i != 0) != invert;
    Node *first = yes ? owner->ctrl->then : owner->ctrl->els;
    *last = yes ? owner->ctrl->els : owner->ctrl->then;
    gate->ctrl->then = first ? first : node(N_NOP, ty_void, gate->tok);
    if (gate->next) {
        Node *block = node(N_BLOCK, ty_void, gate->tok);
        block->body = gate->next;
        gate->ctrl->els = block;
        gate->next = NULL;
    }
    owner->kind = N_BLOCK;
    owner->body = prefix;
    owner->ctrl = NULL;
    return true;
}

static void inline_body(Frame *frame, Function *fn, Node *call, int depth) {
    int levels = 0;
    for (Frame *f = frame; f; f = f->outer) {
        if (f->source->var->sym == fn->var->sym)
            error_tok(call->tok, "recursive call to always_inline function '%s'", fn->var->name);
        if (++levels > MAX_INLINE_DEPTH)
            error_tok(call->tok, "always_inline call chain too deep");
    }
    Type *ft = fn->var->ty;
    if (ft->variadic || fn->uses_va || (ft->oldstyle && ft->params))
        error_tok(call->tok, "cannot inline function '%s' with variable arguments", fn->var->name);
    if (constant_guard(fn, call))
        return;
    Clone c = { .budget = frame->budget, .inlining = true };
    copy_locals(&c, fn);
    Node *arg = call->rhs;
    for (Param *p = ft->params; p; p = p->next) {
        if (!p->var || !arg)
            error_tok(call->tok, "invalid arguments to always_inline function '%s'", fn->var->name);
        if (!p->var->address_taken)
            find(&c, p->var)->constant = argument_constant(p->var, arg);
        arg = arg->next;
    }
    if (arg)
        error_tok(call->tok, "invalid arguments to always_inline function '%s'", fn->var->name);
    Node *body = copy_node(&c, fn->body, 0);
    Function *dest = frame->caller;
    install_locals(&c, dest, fn, depth);
    Node *expr = node(N_STMT_EXPR, call->ty, call->tok);
    Node **tail = bind_arguments(&c, ft->params, call->rhs, body->body, &expr->body);
    Frame nested = { frame, dest, fn, frame->budget, NULL };
    walk(&nested, body, depth);

    Node *ret = body->body;
    if (c.returns.len == 1)
        while (ret && ret->next)
            ret = ret->next;
    if (!c.dynamic && !body->rhs && c.returns.len == 1 && ret &&
        ret->kind == N_RETURN && ret->lhs && !indirect_value(call->ty)) {
        /* A single trailing return is already in evaluation order. Avoid
           introducing a result variable and a branch across its value. */
        if (expr->body || body->body != ret) {
            ret->kind = N_EXPR;
            *tail = body->body;
        } else {
            expr = ret->lhs;
        }
    } else {
        if (c.dynamic) {
            /* Capture the entry stack once. A return may cross an arbitrary
               number of VLA scopes or precede the first allocation. */
            Var *saved = temporary(dest, ty_ulong, call->tok);
            Var *slot = temporary(dest, ty_ulong, call->tok);
            saved->address_taken = slot->is_vla = true;
            Node *save = node(N_VLA, ty_void, call->tok);
            save->var = slot;
            save->lhs = num(0, ty_ulong, call->tok);
            save->rhs = ref_var(saved, call->tok);
            expr->rhs = ref_var(saved, call->tok);
            *tail = expression_stmt(save);
            tail = &(*tail)->next;
        }
        *tail = body;
        if (inline_guard(frame->guard, call, &c, expr->body, body))
            return;
        lower_returns(&c, dest, expr, body);
    }
    Node *next = call->next;
    Type *ty = call->ty;
    *call = *expr;
    call->next = next;
    call->ty = ty;
}

/* Inline small wrappers into explicitly placed functions. A second,
   tighter limit covers leaf helpers called by inlined asm blocks, where
   a separate call could cross a change in machine state. Refuse dynamic
   frames and labels, and bound inspection and transitive growth. */
static bool small_helper(Node *list, int *left, bool leaf) {
    for (Node *n = list; n; n = n->next) {
        if (--*left < 0 || (leaf && n->kind == N_BUILTIN && n->builtin != BI_CONSTANT_P))
            return false;
        if (leaf && n->kind == N_CALL) {
            /* A mandatory inline can still form a leaf. Charge its body
               to the same limit and check it before copying the wrapper. */
            Node *target = n->lhs;
            while (target->kind == N_CAST)
                target = target->lhs;
            if (target->kind != N_VAR || target->ty->kind != TY_FUNC ||
                !target->var->always_inline || !target->var->sym)
                return false;
            Function *inner = target->var->sym->aux;
            if (!inner || !small_helper(inner->body, left, true))
                return false;
        }
        switch (n->kind) {
        case N_LABEL_ADDR: case N_LABEL: case N_GOTO: case N_INDIRECT_GOTO:
        case N_VLA: case N_ALLOCA: case N_VA_START: case N_VA_ARG:
        case N_SWITCH: case N_FOR:
            return false;
        case N_ASM: {
            InlineAsm *a = n->assembly;
            if (!a->is_inline || a->is_volatile || a->is_goto)
                return false;
            for (int i = 0; i < a->outputs + a->inputs; i++)
                if (!small_helper(a->operands[i].expr, left, leaf))
                    return false;
            break;
        }
        case N_DO:
            /* A do-while(0) macro is a single execution, not a loop. */
            if (n->ctrl->cond->kind != N_INT || n->ctrl->cond->val || n->ctrl->cond->hi ||
                !small_helper(n->body, left, leaf))
                return false;
            break;
        case N_BLOCK: case N_STMT_EXPR:
            if (!small_helper(n->body, left, leaf))
                return false;
            break;
        case N_COND: case N_IF:
            if (!small_helper(n->ctrl->cond, left, leaf) ||
                !small_helper(n->ctrl->then, left, leaf) ||
                !small_helper(n->ctrl->els, left, leaf))
                return false;
            break;
        default:
            break;
        }
        if (!small_helper(n->lhs, left, leaf) || !small_helper(n->rhs, left, leaf))
            return false;
    }
    return true;
}

/* A direct function designator has a fixed address, unlike a read from a
   pointer variable. Only peel pointer casts and a single address-of. */
Symbol *function_address(Node *n) {
    while (n->kind == N_CAST && n->ty->kind == TY_PTR)
        n = n->lhs;
    if (n->kind == N_ADDR)
        n = n->lhs;
    return n->kind == N_VAR && n->ty->kind == TY_FUNC ? n->var->sym : NULL;
}

/* Different callers may supply distinct constants that still make a
   wrapper's checks redundant. Inline these small private definitions
   separately when every argument is a literal or a function address. */
static bool constant_wrapper(Function *fn, Node *call) {
    Type *ft = fn->var->ty;
    if (!ft->params || (ft->base->kind != TY_VOID && !integer(ft->base)) ||
        call->lhs->kind != N_CAST || call->lhs->lhs->kind != N_VAR ||
        !compatible(call->lhs->lhs->ty, ft))
        return false;
    Node *arg = call->rhs;
    for (Param *p = ft->params; p; p = p->next) {
        if (!arg || !p->var || p->bound || !compatible(arg->ty, p->ty) ||
            (!(arg->kind == N_INT && integer(arg->ty)) && !function_address(arg)))
            return false;
        arg = arg->next;
    }
    return !arg;
}

/* A parameterless wrapper that only calls a function with fixed inputs
   can travel with a sectioned caller even without an inline hint. Exclude
   casts of the wrapper, indirect calls and frame-dependent builtins. */
static bool fixed_call_wrapper(Function *fn, Node *call) {
    Type *ft = fn->var->ty;
    Node *body = fn->body->body;
    if (fn->var->noinline || fn->locals || ft->params || ft->base->kind != TY_VOID ||
        call->rhs || call->lhs->kind != N_CAST || call->lhs->lhs->kind != N_VAR ||
        !compatible(call->lhs->lhs->ty, ft) || !body || body->next ||
        body->kind != N_EXPR || !body->lhs || body->lhs->kind != N_CALL ||
        !function_address(body->lhs->lhs))
        return false;
    for (Node *arg = body->lhs->rhs; arg; arg = arg->next)
        if (!constant_tree(arg, 0))
            return false;
    return true;
}

static Function *callee(Frame *frame, Node *call) {
    Node *n = call->lhs;
    while (n->kind == N_CAST || n->kind == N_ADDR || n->kind == N_DEREF)
        n = n->lhs;
    if (n->kind != N_VAR || n->ty->kind != TY_FUNC)
        return NULL;
    Var *v = n->var;
    if (v->noinline || !v->sym || !v->sym->aux)
        return NULL;
    Function *fn = v->sym->aux;
    if (v->always_inline)
        return fn;
    bool section = frame->caller->var->sym->section_name != NULL;
    if (!opt.kernel || !opt.optimize || !v->sym->local ||
        v->sym->section_name || v->sym->weak ||
        fn->var->ty->variadic || fn->var->ty->oldstyle || fn->uses_va ||
        *frame->budget < MAX_EXPANDED - 8192)
        return NULL;
    if (!v->is_inline && !(section && fixed_call_wrapper(fn, call)))
        return NULL;
    /* An "asm inline" is a size hint. Give it a bounded allowance,
       including all operands. Single-return wrappers also qualify when
       a caller uses asm directly, as they do after mandatory inlining. */
    bool hinted = frame->source->has_asm && fn->has_asm;
    Node *body = fn->body->body;
    bool asm_body = frame->source->has_asm && (frame->outer || fn->has_asm ||
                    (body && body->kind == N_RETURN && !body->next));
    bool wrapper = !section && constant_wrapper(fn, call);
    if (!section && !asm_body && !wrapper)
        return NULL;
    int levels = 0;
    for (Frame *f = frame; f; f = f->outer)
        if (f->source->var->sym == v->sym || ++levels > 6)
            return NULL;
    int left = hinted ? 80 : section ? 48 : 32;
    return small_helper(fn->body, &left, !section && !wrapper) ? fn : NULL;
}

/* Expand argument calls before entering their callee. Thus f(f(x)) is
   ordinary nesting, while a call in f's own definition is recursion. */
static void walk(Frame *frame, Node *list, int depth) {
    if (++depth > MAX_TREE_DEPTH)
        error_tok(list->tok, "expression too deep during always_inline expansion");
    for (Node *n = list; n; n = n->next) {
        if (n->kind == N_BUILTIN &&
            (n->builtin == BI_CONSTANT_P || n->builtin == BI_OBJECT_SIZE))
            continue;
        if (n->lhs)
            walk(frame, n->lhs, depth);
        if (n->rhs)
            walk(frame, n->rhs, depth);
        if (n->kind == N_BLOCK || n->kind == N_STMT_EXPR) {
            if (n->body)
                walk(frame, n->body, depth);
        } else if (n->kind == N_COND || (n->kind >= N_IF && n->kind <= N_SWITCH)) {
            /* The condition may replace its enclosing if with a block.
               Visit the original arms exactly once. */
            Control *c = n->ctrl;
            Node *body = n->body;
            if (c->init) walk(frame, c->init, depth);
            if (c->cond) {
                Frame test = *frame;
                test.guard = n->kind == N_IF ? n : NULL;
                walk(&test, c->cond, depth);
            }
            if (c->then) walk(frame, c->then, depth);
            if (c->els) walk(frame, c->els, depth);
            if (c->inc) walk(frame, c->inc, depth);
            if (body) walk(frame, body, depth);
        } else if (n->kind == N_ASM) {
            InlineAsm *a = n->assembly;
            for (int i = 0; i < a->outputs + a->inputs; i++)
                walk(frame, a->operands[i].expr, depth);
        } else if (n->kind == N_CALL) {
            Function *fn = callee(frame, n);
            if (fn)
                inline_body(frame, fn, n, depth);
        }
    }
}

void expand_calls(Function *fn) {
    int budget = MAX_EXPANDED;
    Frame frame = { NULL, fn, fn, &budget, NULL };
    walk(&frame, fn->body, 0);
}
