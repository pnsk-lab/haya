#include "parse.h"
#include "x64.h"

/* A postorder pass calls the constant evaluator only on literal operands:
   re-evaluating a growing nonconstant subtree at each parent is quadratic.
   Keep runtime floating operations intact, including their rounding mode. */
static void replace(Node *n, Node *src) {
    Node *next = n->next; /* the surrounding statement or argument list */
    *n = *src;
    n->next = next;
}

static void literal(Node *n, int64_t value) {
    n->kind = N_INT;
    n->val = value;
    n->hi = value < 0 ? UINT64_MAX : 0;
    n->lhs = n->rhs = NULL;
}

static bool nonzero(Node *n) {
    return n->val != 0 || (int128(n->ty) && n->hi);
}

static void fold(Node *n) {
    Constant c;
    if (evaluate(n, &c) && !c.sym) {
        literal(n, c.i);
        if (int128(n->ty))
            n->hi = c.hi;
    }
}

static void reduce_div(Node *n, NodeKind op, Type *ty) {
    uint64_t d = (uint64_t)n->rhs->val;
    if (int128(ty) || !ty->is_unsigned || !d || (d & (d - 1)))
        return;
    if (op == N_MOD) {
        op = N_BITAND;
        n->rhs = num((int64_t)(d - 1), ty, n->rhs->tok);
    } else {
        int count = 0;
        for (; d > 1; d >>= 1)
            ++count;
        op = N_SHR;
        n->rhs = num(count, ty_int, n->rhs->tok);
    }
    if (n->kind == N_UPDATE)
        n->op = op;
    else
        n->kind = op;
}

/* Retain evaluation of x in x * 0, x % 1 etc. A plain local read can be
   dropped, while volatile reads, calls, updates and traps must survive. */
static void result_after_lhs(Node *n, int64_t value) {
    Node *x = n->lhs;
    if (x->kind == N_VAR && !x->ty->is_volatile && !x->ty->is_atomic) {
        literal(n, value);
    } else {
        n->kind = N_COMMA;
        n->rhs = num(value, n->ty, n->tok);
    }
}

/* A defined private function designates a non-null pointer even when
   dereferencing address zero is allowed. Do not infer this from a prior
   access, a linker-defined address, a weak name or an integer conversion. */
static bool nonnull_function(Node *n) {
    if (n->ty->kind != TY_PTR)
        return false;
    Symbol *s = function_address(n);
    return s && s->local && !s->weak && !s->alias && !s->section_name &&
           (s->sec == SEC_TEXT || s->aux); /* emitted or deferred definition */
}

static void simplify_binary(Node *n) {
    Node *a = n->lhs, *b = n->rhs;
    if (a->kind == N_INT && b->kind == N_INT) {
        fold(n);
        return;
    }
    if (int128(a->ty) || int128(b->ty))
        return; /* the identities below inspect one machine word */

    /* Expose immediate operands to the instruction selector. */
    if (a->kind == N_INT) {
        if (n->ty->kind == TY_PTR)
            return; /* keep the base pointer on the left */
        switch (n->kind) {
        case N_ADD: case N_MUL: case N_BITAND: case N_BITOR: case N_BITXOR:
        case N_EQ: case N_NE:
            break;
        case N_LT: n->kind = N_GT; break;
        case N_GT: n->kind = N_LT; break;
        case N_LE: n->kind = N_GE; break;
        case N_GE: n->kind = N_LE; break;
        default: return;
        }
        n->lhs = b;
        n->rhs = a;
        a = n->lhs;
        b = n->rhs;
    }
    if (b->kind != N_INT)
        return;

    int64_t k = b->val;
    bool identity = false;
    switch (n->kind) {
    case N_ADD: case N_SUB: case N_SHL: case N_SHR: case N_BITOR: case N_BITXOR:
        identity = !k;
        break;
    case N_BITAND:
        identity = k == -1 || (a->ty->size == 4 && k == UINT32_MAX);
        if (!k || (!identity && !(possible_bits(a) & (uint64_t)k)))
            result_after_lhs(n, 0);
        break;
    case N_GT: case N_LE:
        if (k && (a->ty->is_unsigned || k > 0) && possible_bits(a) <= (uint64_t)k)
            result_after_lhs(n, n->kind == N_LE);
        break;
    case N_GE: case N_LT:
        if (k && (a->ty->is_unsigned || k > 0) && possible_bits(a) < (uint64_t)k)
            result_after_lhs(n, n->kind == N_LT);
        break;
    case N_EQ: case N_NE:
        if (!k && nonnull_function(a))
            literal(n, n->kind == N_NE);
        else if (k && ((uint64_t)k & ~possible_bits(a)))
            result_after_lhs(n, n->kind == N_NE);
        break;
    case N_MUL:
        identity = k == 1;
        if (!k)
            result_after_lhs(n, 0);
        break;
    case N_DIV: case N_MOD:
        if (k != 1)
            reduce_div(n, n->kind, n->ty);
        else if (n->kind == N_MOD)
            result_after_lhs(n, 0);
        else
            identity = true;
        break;
    default: break;
    }
    if (identity && a->ty == n->ty)
        replace(n, a);
}

static void logical_result(Node *n, Node *operand) {
    if (floating(operand->ty) || is_complex(operand->ty))
        return;
    if (operand->kind == N_NOT || (operand->kind >= N_EQ && operand->kind <= N_LOR)) {
        replace(n, operand);
    } else {
        n->kind = N_NE;
        n->lhs = operand;
        n->rhs = num(0, operand->ty, n->tok);
    }
}

/* Reading an automatic integer compound literal immediately after its
   single initializer gives the converted value of that store. Only use
   this in value contexts: &literal, ++literal and asm outputs still
   need an actual object. */
static Node *literal_operand(Node *n) {
    if (n->kind != N_COMPOUND || !integer(n->ty) ||
        n->ty->is_volatile || n->ty->is_atomic)
        return n;
    Node *init = n->lhs;
    if (init && init->kind == N_ASSIGN && init->rhs->kind == N_INT &&
        init->lhs->kind == N_VAR && n->rhs->kind == N_VAR &&
        init->lhs->var == n->rhs->var && !n->rhs->var->sym)
        return init->rhs;
    return n;
}

static void simplify(Node *n) {
    Node *a = n->lhs, *b = n->rhs;
    if (n->kind >= N_ADD && n->kind <= N_GE) {
        if (a->kind == N_COMPOUND)
            n->lhs = a = literal_operand(a);
        if (b->kind == N_COMPOUND)
            n->rhs = b = literal_operand(b);
        if (a->kind == N_INT || b->kind == N_INT)
            simplify_binary(n);
        else if ((n->kind == N_EQ || n->kind == N_NE) && a->ty->kind == TY_PTR) {
            /* Distinct symbols can be aliases. Prove identity only. */
            Symbol *fn = function_address(a);
            if (fn && fn == function_address(b))
                literal(n, n->kind == N_EQ);
        }
        return;
    }
    if (n->kind >= N_CAST && n->kind <= N_BITNOT && a->kind == N_COMPOUND)
        n->lhs = a = literal_operand(a);
    switch (n->kind) {
    case N_CAST:
        if (a->ty == n->ty)
            replace(n, a);
        else if (n->ty->kind == TY_BOOL && nonnull_function(a))
            literal(n, 1);
        else if (a->kind == N_INT && (integer(n->ty) || n->ty->kind == TY_PTR))
            fold(n);
        break;
    case N_NEG: case N_BITNOT: case N_NOT:
        if (a->kind == N_INT)
            fold(n);
        else if (n->kind == N_NOT && nonnull_function(a))
            literal(n, 0);
        break;
    case N_COMMA:
        if (a->kind == N_INT)
            replace(n, b);
        break;
    case N_ADDR:
        if (a->kind == N_DEREF)
            replace(n, a->lhs);
        break;
    case N_DEREF:
        if (a->kind == N_ADDR)
            replace(n, a->lhs);
        break;
    case N_UPDATE:
        if ((n->op == N_DIV || n->op == N_MOD) && b->kind == N_INT &&
            !a->ty->is_atomic)
            reduce_div(n, n->op, n->calc);
        break;
    default: break;
    }
}

/* Mark direct memory uses independently of explicit address-of. A pointer
   *used* for an indirect access can still reside in a register. */
static void memory(Node *n) {
    /* The walk visits each N_MEMBER separately, including the innermost
       one that directly names the base. Avoid rescanning a member chain. */
    while (n && n->kind == N_CAST)
        n = n->lhs;
    if (n && n->kind == N_COMPOUND)
        n = n->rhs;
    if (n && n->kind == N_VAR)
        n->var->address_taken = true;
}

static bool visit(Function *fn, Node *n, int heat, int depth);

/* Alter only this use as a condition. A pointer used as a value still
   carries its actual address and must never be replaced with integer 1. */
static bool visit_truth(Function *fn, Node **expr, int heat, int depth) {
    bool entry = visit(fn, *expr, heat, depth);
    if (*expr && nonnull_function(*expr))
        *expr = num(1, ty_int, (*expr)->tok);
    return entry;
}

static bool visit_list(Function *fn, Node *list, int heat, int depth) {
    bool entry = false;
    for (Node *p = list; p; p = p->next)
        entry |= visit(fn, p, heat, depth);
    return entry;
}

/* A discarded postfix increment only needs the stored value. */
static void discard_result(Node *n) {
    if (n && n->kind == N_UPDATE)
        n->post = false;
}

/* The last operand determines whether evaluation can complete. */
static bool terminal_expression(Node *n) {
    while (n && (n->kind == N_CAST || n->kind == N_COMMA || n->kind == N_ASSIGN))
        n = n->kind == N_CAST ? n->lhs : n->rhs;
    if (!n)
        return false;
    if (n->kind == N_BUILTIN)
        return n->builtin == BI_TRAP;
    if (n->kind == N_CALL) {
        Symbol *s = function_address(n->lhs);
        return s && s->is_noreturn;
    }
    return false;
}

enum { MAY_RETURN, FALLS_THROUGH, NO_RETURN };
static int termination(Node *s, int *budget);

/* GNU statement expressions in arguments and conditions can also contain
   early returns. Accept only those with plain fallthrough. */
static bool straight_expression(Node *n, int *budget) {
    for (; n; n = n->next) {
        if (--*budget < 0)
            return false;
        if (n->kind == N_STMT_EXPR) {
            for (Node *s = n->body; s; s = s->next)
                if (termination(s, budget) != FALLS_THROUGH)
                    return false;
        }
        if (n->kind == N_COND &&
            (!straight_expression(n->ctrl->cond, budget) ||
             !straight_expression(n->ctrl->then, budget) ||
             !straight_expression(n->ctrl->els, budget)))
            return false;
        if (!straight_expression(n->lhs, budget) || !straight_expression(n->rhs, budget))
            return false;
    }
    return true;
}

/* A bounded search for private wrappers ending in a trap or a call
   which never returns. One early return or unknown edge invalidates the
   proof. Do not infer anything from the name or declared return type. */
static int termination(Node *s, int *budget) {
    if (!s)
        return FALLS_THROUGH;
    if (--*budget < 0)
        return MAY_RETURN;
    switch (s->kind) {
    case N_NOP: case N_RETAIN:
        return FALLS_THROUGH;
    case N_BLOCK:
        for (Node *p = s->body; p; p = p->next) {
            int result = termination(p, budget);
            if (result != FALLS_THROUGH)
                return result;
        }
        return FALLS_THROUGH;
    case N_EXPR: case N_RETURN:
        if (!straight_expression(s->lhs, budget))
            return MAY_RETURN;
        if (terminal_expression(s->lhs))
            return NO_RETURN;
        return s->kind == N_RETURN ? MAY_RETURN : FALLS_THROUGH;
    case N_DO: {
        int body = termination(s->body, budget);
        if (body == FALLS_THROUGH && !straight_expression(s->ctrl->cond, budget))
            return MAY_RETURN;
        return body;
    }
    case N_IF: {
        if (!straight_expression(s->ctrl->cond, budget))
            return MAY_RETURN;
        int a = termination(s->ctrl->then, budget);
        int b = termination(s->ctrl->els, budget);
        return a < b ? a : b;
    }
    case N_ASM: {
        InlineAsm *a = s->assembly;
        if (a->nlabels)
            return MAY_RETURN;
        for (int i = 0; i < a->inputs + a->outputs; i++)
            if (!straight_expression(a->operands[i].expr, budget))
                return MAY_RETURN;
        return FALLS_THROUGH;
    }
    default:
        return MAY_RETURN;
    }
}

void infer_noreturn(Vec *functions) {
    /* Look both ways for wrappers defined before or after a callee. */
    bool changed = true;
    for (int pass = 0; pass < 2 && changed; pass++) {
        changed = false;
        for (int i = 0; i < functions->len; i++) {
            Var *v = functions->data[pass ? functions->len - 1 - i : i];
            Symbol *s = v->sym;
            if (!s->local || !s->aux || s->weak || s->alias || s->is_noreturn)
                continue;
            Function *fn = s->aux;
            Node *start = fn->body;
            if (!fn->has_return && !fn->label_list.len) {
                /* A function with no return statements can only return at
                   the closing brace. Examine its final statement directly. */
                start = start->body;
                while (start && start->next)
                    start = start->next;
            }
            int budget = 96;
            if (termination(start, &budget) == NO_RETURN)
                s->is_noreturn = changed = true;
        }
    }
}

/* A nested block may be the expansion of an inline return. Bound the
   lookahead so deeply nested statements never trigger quadratic rescans. */
static bool transfers(Node *s, int depth) {
    if (!s || depth > 16)
        return false;
    while (s->kind == N_CASE || s->kind == N_LABEL)
        s = s->lhs;
    if (s->kind == N_BLOCK) {
        Node *tail = s->body;
        while (tail && tail->next)
            tail = tail->next;
        return transfers(tail, depth + 1);
    }
    if (s->kind == N_IF)
        return s->ctrl->els && transfers(s->ctrl->then, depth + 1) &&
               transfers(s->ctrl->els, depth + 1);
    if (s->kind == N_EXPR)
        return terminal_expression(s->lhs);
    return s->kind == N_BREAK || s->kind == N_RETURN || s->kind == N_GOTO ||
           s->kind == N_INDIRECT_GOTO || s->kind == N_CONTINUE;
}

/* An inline helper may begin with a compile-time assertion. Recognize
   only statements whose absence of effects is evident after folding. */
static bool empty_statement(Node *s, int depth) {
    if (depth > 16 || s->rhs)
        return false;
    if (s->kind == N_BLOCK) {
        for (Node *p = s->body; p; p = p->next)
            if (!empty_statement(p, depth + 1))
                return false;
        return true;
    }
    if (s->kind == N_DO)
        return s->ctrl->cond->kind == N_INT && !nonzero(s->ctrl->cond) &&
               empty_statement(s->body, depth + 1);
    return s->kind == N_NOP || (s->kind == N_EXPR && s->lhs->kind == N_INT);
}

/* Stop at an unconditional transfer, but resume at any statement that
   can be entered by a label, including nested cases and asm goto targets. */
static bool visit_statements(Function *fn, Node *block, int heat, int depth) {
    bool entry = false, dead = false;
    Node **link = &block->body;
    while (*link) {
        Node *s = *link;
        bool result = !s->next && s->kind == N_EXPR &&
                      block->kind == N_STMT_EXPR && block->ty->kind != TY_VOID;
        bool reachable = visit(fn, result ? s->lhs : s, heat, depth);
        entry |= reachable;
        if (dead && !reachable) {
            *link = s->next;
            continue;
        }
        link = &s->next;
        dead = s->next && transfers(s, 0);
    }
    return entry;
}

/* A comma expression or an inlined wrapper may have a fixed result even
   when its evaluation cannot be dropped. Keep that evaluation at the old
   control point, including the short-circuit order of logical operators. */
Node *fixed_result(Node *n, int depth) {
    if (n->kind == N_COMPOUND)
        n = literal_operand(n);
    if (n->kind == N_INT)
        return n;
    if (depth > 16)
        return NULL;
    if ((n->kind == N_BITAND || n->kind == N_VAR) && !possible_bits(n))
        return num(0, n->ty, n->tok);
    if (n->kind == N_VAR && n->ty->kind == TY_PTR && !n->var->sym &&
        n->var->known_zero == UINT64_MAX)
        return num(0, n->ty, n->tok);
    if (n->kind == N_COND && n->ctrl->cond->kind == N_INT)
        return fixed_result(nonzero(n->ctrl->cond) ? n->ctrl->then : n->ctrl->els, depth + 1);
    if (n->kind == N_COMMA)
        return fixed_result(n->rhs, depth + 1);
    if (n->kind == N_STMT_EXPR) {
        Node *s = n->body;
        while (s && s->next)
            s = s->next;
        return s && s->kind == N_EXPR ? fixed_result(s->lhs, depth + 1) : NULL;
    }
    if (n->kind == N_CAST && (integer(n->ty) || n->ty->kind == TY_PTR)) {
        Node *v = fixed_result(n->lhs, depth + 1);
        if (v && !int128(n->ty) && !int128(v->ty))
            return num(v->val, n->ty, n->tok);
    }
    if (n->kind == N_NOT || ((n->kind == N_EQ || n->kind == N_NE) &&
                              n->rhs->kind == N_INT && !nonzero(n->rhs))) {
        Node *v = fixed_result(n->lhs, depth + 1);
        if (v)
            return num(nonzero(v) == (n->kind == N_NE), n->ty, n->tok);
    }
    if (n->kind == N_LAND || n->kind == N_LOR) {
        bool short_value = n->kind == N_LOR;
        Node *a = fixed_result(n->lhs, depth + 1);
        if (a && nonzero(a) == short_value)
            return num(short_value, n->ty, n->tok);
        Node *b = fixed_result(n->rhs, depth + 1);
        if (b && (a || nonzero(b) == short_value))
            return num(nonzero(b), n->ty, n->tok);
    }
    return NULL;
}

/* Keep the switch itself as the target for nested breaks. A constant
   selector can jump straight to its chosen label, then run the ordinary
   fallthrough path. Only trim flat case lists with no other entry point. */
static bool visit_switch(Function *fn, Node *n, int heat, int depth) {
    Control *c = n->ctrl;
    Node *block = n->body;
    Node *key = fixed_result(c->cond, 0);
    if (!key || key->ty->size > 8 || block->kind != N_BLOCK || block->rhs)
        return visit(fn, block, heat, depth);

    Node *target = c->defcase;
    int64_t x = key->val;
    for (Node *s = c->cases; s; s = s->arm->next) {
        int64_t lo = s->arm->lo, hi = s->arm->hi;
        if (key->ty->is_unsigned ? (uint64_t)x >= (uint64_t)lo && (uint64_t)x <= (uint64_t)hi
                                 : x >= lo && x <= hi) {
            target = s;
            break;
        }
    }

    Node *first = NULL, *last = NULL;
    bool entry = false;
    for (Node *s = block->body; s; s = s->next) {
        Node *p = s;
        while (p->kind == N_CASE) {
            if (p == target)
                first = s;
            p = p->lhs;
        }
        entry |= visit(fn, p, heat, depth + 1);
        if (first && !last && transfers(p, 0))
            last = s;
    }
    /* A nested case (e.g. Duff's device) or ordinary goto label can be
       reached independently. Leave the entire switch intact in that case. */
    if (entry || (target && !first))
        return true;
    if (!target) {
        n->kind = c->cond == key ? N_NOP : N_EXPR;
        if (n->kind == N_EXPR)
            n->lhs = c->cond;
        n->body = NULL;
        n->ctrl = NULL;
    } else {
        block->body = first;
        if (last)
            last->next = NULL;
        c->cases = NULL;
        c->defcase = target;
        target->arm->next = NULL;
    }
    return false;
}

/* Over-aligned scalar spills and x87 / wide arithmetic can use 16-byte
   temporaries even without a matching local. Ordinary aggregate lvalues
   already have storage and are represented by addresses. */
static bool wide_temp(Type *ty) {
    return int128(ty) || ty->kind == TY_LDOUBLE || ty->kind == TY_CLDOUBLE ||
           (ty->align > 8 && scalar(ty));
}

/* A label or a case may be reached even inside an untaken branch.
   Return whether an outside jump into this subtree is possible. */
static bool visit(Function *fn, Node *n, int heat, int depth) {
    if (!n)
        return false;
    if (++depth > 8192)
        error_tok(n->tok, "optimizer expression nesting too deep");

    if (n->kind == N_CALL)
        inline_call(fn, n);
    if (opt.stack8 && !ilp32() && !fn->realign) {
        if ((n->ty && wide_temp(n->ty)) ||
            (n->kind == N_UPDATE && wide_temp(n->calc)) ||
            (n->kind == N_CALL && n->lhs->ty->base->ms_abi))
            fn->realign = true;
    }
    if (n->kind == N_CALL || n->kind == N_VA_ARG) {
        fn->calls = true;
        Type *ty = n->ty;
        int boundary = sysv_boundary();
        if (ty->align > boundary || (ty->origin && ty->origin->align > boundary))
            fn->realign = true;
    }
    switch (n->kind) {
    case N_INT: case N_FLOAT: case N_NOP: return false;
    case N_VAR:
        if (n->var->has_integer_init && !n->var->address_taken &&
            !n->var->sym->asm_referenced) {
            literal(n, n->var->integer_init);
            return false;
        }
        /* Negative temporary scores distinguish candidates from globals
           and ineligible locals. Saturation avoids overflow on huge inputs. */
        if (n->var->reg < 0 && n->var->reg > INT_MIN / 2)
            n->var->reg -= heat;
        return false;
    case N_BLOCK:
        memory(n->rhs); /* saved VLA stack pointer */
        return visit_statements(fn, n, heat, depth);
    case N_STMT_EXPR: {
        memory(n->rhs);
        visit_statements(fn, n, heat, depth);
        if (!n->rhs && (integer(n->ty) || n->ty->kind == TY_PTR)) {
            Node *s = n->body;
            while (s && s->next && empty_statement(s, 0))
                s = s->next;
            /* Preserve direct calls through a GNU statement expression
               whose only runtime value is a function designator. */
            if (s && !s->next && s->kind == N_EXPR && n->ty == s->lhs->ty &&
                (s->lhs->kind == N_INT || function_address(s->lhs)))
                replace(n, s->lhs);
        }
        /* A jump from outside a statement expression is forbidden. */
        return false;
    }
    case N_ASM: {
        InlineAsm *a = n->assembly;
        fn->has_asm = true;
        for (int i = 0; i < a->outputs + a->inputs; i++)
            visit(fn, a->operands[i].expr, heat, depth);
        return false;
    }
    case N_IF: case N_COND: {
        bool entry = visit_truth(fn, &n->ctrl->cond, heat, depth);
        Node *cond = n->ctrl->cond;
        Node *known = fixed_result(cond, 0);
        bool take = known && nonzero(known);
        bool yes = visit(fn, n->ctrl->then, known && !take ? 0 : heat, depth);
        bool no = visit(fn, n->ctrl->els, take ? 0 : heat, depth);
        if (known && !(take ? no : yes)) {
            Node *chosen = take ? n->ctrl->then : n->ctrl->els;
            if (n->kind == N_COND) {
                if (cond == known) {
                    replace(n, chosen);
                } else {
                    n->kind = N_COMMA;
                    n->lhs = cond;
                    n->rhs = chosen;
                    n->ctrl = NULL;
                }
            } else {
                /* Keep the chosen statement intact: switch case chains can
                   point directly at it, and a compound contains a scope. */
                if (cond != known) {
                    Node *test = node(N_EXPR, ty_void, cond->tok);
                    test->lhs = cond;
                    test->next = chosen;
                    chosen = test;
                }
                n->kind = N_BLOCK;
                n->body = chosen;
                n->ctrl->cond = n->ctrl->then = n->ctrl->els = NULL;
            }
        }
        return entry || yes || no;
    }
    case N_FOR: case N_DO: {
        memory(n->rhs);
        int hot = heat < 512 ? 8 * heat : heat;
        bool entry = visit(fn, n->ctrl->init, heat, depth);
        bool inside = visit_truth(fn, &n->ctrl->cond, hot, depth);
        Node *cond = n->kind == N_FOR ? n->ctrl->cond : NULL;
        Node *known = cond ? fixed_result(cond, 0) : NULL;
        if (known && !nonzero(known))
            hot = 0;
        inside |= visit(fn, n->body, hot, depth);
        discard_result(n->ctrl->inc);
        inside |= visit(fn, n->ctrl->inc, hot, depth);
        if (known && nonzero(known)) {
            if (cond == known)
                n->ctrl->cond = NULL;
        } else if (known && !inside) {
            /* A false pre-test still runs once after the initializer. */
            n->kind = N_BLOCK;
            n->body = n->ctrl->init;
            if (cond != known) {
                Node *test = node(N_EXPR, ty_void, cond->tok);
                test->lhs = cond;
                if (n->body)
                    n->body->next = test;
                else
                    n->body = test;
            }
            n->ctrl->init = n->ctrl->cond = n->ctrl->inc = NULL;
        }
        return entry || inside;
    }
    case N_SWITCH: {
        bool entry = visit(fn, n->ctrl->cond, heat, depth);
        entry |= visit_switch(fn, n, heat, depth);
        return entry;
    }
    case N_LABEL: case N_CASE:
        do {
            n = n->lhs;
        } while (n && (n->kind == N_LABEL || n->kind == N_CASE));
        visit(fn, n, heat, depth);
        return true;
    case N_BREAK: case N_CONTINUE: case N_GOTO:
        memory(n->rhs);
        return false;
    case N_CALL: {
        bool entry = visit(fn, n->lhs, heat, depth);
        entry |= visit_list(fn, n->rhs, heat, depth);
        return entry;
    }
    case N_BUILTIN: {
        if (n->builtin == BI_CONSTANT_P || n->builtin == BI_OBJECT_SIZE ||
            n->builtin == BI_OVERFLOW_P) {
            int64_t value;
            if (fold_builtin(n, &value)) {
                literal(n, value);
                return false;
            }
        }
        bool entry = visit_list(fn, n->lhs, heat, depth);
        if (n->lhs && n->lhs->kind == N_INT && !n->lhs->next &&
            n->builtin >= BI_BSWAP && n->builtin <= BI_POPCOUNT)
            fold(n);
        return entry;
    }
    case N_LAND: case N_LOR: {
        bool entry = visit_truth(fn, &n->lhs, heat, depth);
        bool known = n->lhs->kind == N_INT;
        bool is_or = n->kind == N_LOR;
        Node *value = fixed_result(n->lhs, 0);
        bool skip = value && nonzero(value) == is_or;
        bool right = visit_truth(fn, &n->rhs, skip ? 0 : heat, depth);
        if (skip && !right) {
            if (known)
                literal(n, is_or);
            else
                result_after_lhs(n, is_or);
        } else if (known && n->rhs->kind == N_INT)
            fold(n);
        else if (known && !skip)
            logical_result(n, n->rhs);
        else if (!known && n->rhs->kind == N_INT &&
                 !floating(n->lhs->ty) && !is_complex(n->lhs->ty)) {
            if (nonzero(n->rhs) == is_or)
                result_after_lhs(n, is_or);
            else
                logical_result(n, n->lhs);
        }
        return entry || right;
    }
    case N_EXPR: case N_COMMA:
        discard_result(n->lhs);
        break;
    case N_CAST:
        if (n->ty->kind == TY_VOID)
            discard_result(n->lhs);
        break;
    case N_ZERO: case N_COPY: case N_ADDR: case N_MEMBER:
        memory(n->lhs);
        if (n->kind == N_COPY)
            memory(n->rhs);
        break;
    case N_COMPOUND: case N_VLA:
        memory(n->rhs);
        if (n->kind == N_VLA)
            n->var->address_taken = true;
        break;
    default: break;
    }
    int lhs_heat = n->kind == N_UPDATE && n->lhs->kind == N_VAR ? 2 * heat : heat;
    bool entry = visit(fn, n->lhs, lhs_heat, depth);
    entry |= visit(fn, n->rhs, heat, depth);
    simplify(n);
    return entry;
}

static bool candidate(Var *v) {
    Type *ty = v->ty;
    return !v->sym && !v->address_taken && !v->is_vla &&
           !ty->is_volatile && !ty->is_atomic &&
           (ty->kind == TY_PTR || integer(ty)) &&
           (ty->size == 1 || ty->size == 2 || ty->size == 4 || ty->size == 8);
}

/* Small, plain structs that are used exclusively through their fields can
   be split into scalar locals. Perform this optional check before rewriting
   expressions: folding an identity can replace a node in place. A single
   whole-object read, copy, clear, or address exposure prevents the split. */
enum { MAX_FIELDS = 4 };

static bool splittable(Var *v) {
    Type *ty = v->ty;
    if (ty->kind != TY_STRUCT || v->sym || v->address_taken || v->is_param ||
        v->is_vla || ty->is_atomic || ty->is_volatile)
        return false;
    int count = 0;
    for (Field *f = ty->fields; f; f = f->next) {
        if (++count > MAX_FIELDS || f->bitfield || !f->name ||
            f->ty->is_atomic || f->ty->is_volatile ||
            (!integer(f->ty) && f->ty->kind != TY_PTR))
            return false;
    }
    return count != 0;
}

static int field_number(Var *root, Node *n) {
    int i = 0;
    for (Field *f = root->ty->fields; f; f = f->next, ++i)
        if (f->offset == n->field->offset && f->ty->kind == n->ty->kind)
            return i;
    return -1;
}

static bool record_uses(Node *list, Vec *uses, bool memory_only, int depth) {
    if (++depth > 512)
        return false; /* leave unusually deep trees to the general pass */
    for (Node *n = list; n; n = n->next) {
        if (n->kind == N_VAR) {
            /* A fixed global register can also have a positive index.
               Only record temporaries belong to the split candidate set. */
            if (n->var->reg && n->var->ty->kind == TY_STRUCT)
                n->var->reg = 0;
            continue;
        }
        if (n->kind == N_MEMBER && n->lhs->kind == N_VAR) {
            Var *v = n->lhs->var;
            if (!v->reg)
                continue;
            if (memory_only || n->ty->is_volatile || n->ty->is_atomic ||
                n->field->bitfield || field_number(v, n) < 0)
                v->reg = 0;
            else
                push(&uses[v->reg - 1], n);
            continue;
        }
        bool direct = memory_only || n->kind == N_ADDR || n->kind == N_ZERO ||
                      n->kind == N_COPY || n->kind == N_COMPOUND;
        if (n->lhs && !record_uses(n->lhs, uses, direct, depth))
            return false;
        if (n->rhs && !record_uses(n->rhs, uses, direct, depth))
            return false;
        if (n->kind == N_BLOCK || n->kind == N_STMT_EXPR) {
            if (!record_uses(n->body, uses, direct, depth))
                return false;
        } else if (n->kind == N_COND || n->kind == N_IF || n->kind == N_FOR ||
                   n->kind == N_DO || n->kind == N_SWITCH) {
            if ((n->ctrl->cond && !record_uses(n->ctrl->cond, uses, direct, depth)) ||
                (n->ctrl->then && !record_uses(n->ctrl->then, uses, direct, depth)) ||
                (n->ctrl->els && !record_uses(n->ctrl->els, uses, direct, depth)) ||
                (n->ctrl->init && !record_uses(n->ctrl->init, uses, direct, depth)) ||
                (n->ctrl->inc && !record_uses(n->ctrl->inc, uses, direct, depth)) ||
                (n->body && !record_uses(n->body, uses, direct, depth)))
                return false;
        }
    }
    return true;
}

static void split_records(Function *fn, int count) {
    Vec *uses = ARRAY(Vec, count);
    if (!record_uses(fn->body, uses, false, 0))
        return;
    Var **link = &fn->locals;
    while (*link) {
        Var *v = *link;
        if (!v->reg || !uses[v->reg - 1].len) {
            link = &v->next;
            continue;
        }
        Vec *refs = &uses[v->reg - 1];
        v->reg = 0;
        *link = v->next;
        Var *parts[MAX_FIELDS] = {0};
        for (int j = 0; j < refs->len; j++) {
            Node *n = refs->data[j];
            if (n->kind == N_VAR)
                continue; /* shared expression, already replaced */
            int i = field_number(v, n);
            if (!parts[i]) {
                Var *s = NEW(Var);
                s->ty = n->ty;
                s->align = n->ty->align;
                s->used = true;
                s->tok = n->tok;
                s->next = *link;
                *link = s;
                link = &s->next;
                parts[i] = s;
            }
            n->kind = N_VAR;
            n->lhs = NULL;
            n->var = parts[i];
        }
    }
}

/* A variable may have occurred only in a discarded expression, a folded
   branch, or a template expanded before simplification. Mark only homes
   still read or written by the final typed tree. */
static void live_homes(Node *list) {
    for (Node *s = list; s; s = s->next) {
        Node *n = s;
        while (n->kind == N_CASE || n->kind == N_LABEL)
            n = n->lhs;
        if (n->kind == N_VAR || n->kind == N_VLA)
            n->var->used = true;
        if (n->lhs)
            live_homes(n->lhs);
        if (n->rhs)
            live_homes(n->rhs);
        if (n->kind == N_BLOCK || n->kind == N_STMT_EXPR) {
            live_homes(n->body);
        } else if (n->kind == N_COND || (n->kind >= N_IF && n->kind <= N_SWITCH)) {
            Control *c = n->ctrl;
            live_homes(c->init);
            live_homes(c->cond);
            live_homes(c->then);
            live_homes(c->els);
            live_homes(c->inc);
            live_homes(n->body);
        } else if (n->kind == N_ASM) {
            InlineAsm *a = n->assembly;
            for (int i = 0; i < a->inputs + a->outputs; i++)
                live_homes(a->operands[i].expr);
        }
    }
}

static void prune_homes(Function *fn) {
    bool locals = false;
    for (Var *v = fn->locals; v; v = v->next) {
        v->used = v->is_param; /* ABI setup writes these before the body */
        locals |= !v->is_param;
    }
    if (!locals)
        return;
    live_homes(fn->body);
    Var **p = &fn->locals;
    while (*p) {
        if ((*p)->used)
            p = &(*p)->next;
        else
            *p = (*p)->next;
    }
}

/* Distinct blocks at the same lexical depth cannot be active together.
   Share only plain, non-escaping scalars. Keep private slots for parameters,
   aggregates (their addresses represent values), and VLA bookkeeping.
   Lexical levels are even. Inlined calls use odd levels indexed by AST
   nesting, so nested argument evaluations have distinct slots. */
static void share_homes(Function *fn) {
    int depth = 0;
    bool multiple = false;
    struct HomeScope *first = NULL;
    for (Var *v = fn->locals; v; v = v->next) {
        if (!v->space || v->reg || v->is_param || v->asm_register || !candidate(v)) {
            v->space = NULL;
            continue;
        }
        v->space->next = 0;
        if (v->space->level > depth)
            depth = v->space->level;
        if (!first)
            first = v->space;
        else if (first != v->space)
            multiple = true;
    }
    if (!multiple)
        return;
    Vec *levels = ARRAY(Vec, depth + 1);
    for (Var *v = fn->locals; v; v = v->next) {
        if (!v->space)
            continue;
        Vec *slots = &levels[v->space->level];
        int i = v->space->next++;
        if (i == slots->len) {
            push(slots, v);
        } else {
            Var *owner = slots->data[i];
            if (v->align <= owner->align && v->ty->size <= owner->ty->size)
                v->shared = owner;
        }
    }
}

void optimize_function(Function *fn) {
    propagate_constants(fn);
    /* Extended assembly manages its own registers. Leave homes for
       operands and all values that must be live across a template. */
    if (fn->has_asm || ilp32()) {
        visit(fn, fn->body, 1, 0);
        if (!ilp32()) {
            prune_homes(fn);
            share_homes(fn);
        }
        return;
    }
    /* The optional field scan uses one-based indices. A zero index
       means that a whole-object use has ruled out scalar replacement. */
    int records = 0;
    for (Var *v = fn->locals; v; v = v->next)
        v->reg = splittable(v) ? ++records : 0;
    if (records)
        split_records(fn, records);

    for (Var *v = fn->locals; v; v = v->next)
        v->reg = candidate(v) ? -1 : 0;
    visit(fn, fn->body, 1, 0);
    prune_homes(fn);

    /* R9..R11 are free after parameter setup for simple leaf functions.
       Keep R8 free for compare-and-exchange. Incoming register moves and
       over-aligned stack arguments need the full bank in the general ABI. */
    Type *ft = fn->var->ty;
    bool leaf = !fn->calls && !ft->variadic && !indirect_value(ft->base) && !ft->ms_abi;
    int params = 0;
    for (Param *a = ft->params; leaf && a; a = a->next)
        leaf = ++params <= 5 && scalar(a->ty) && !is_complex(a->ty) && a->ty->size <= 8;
    static const int bank[] = { R9, R10, R11, RBX, R12, R13, R14, R15 };
    int first = leaf ? 0 : 3;
    int limit = (int)COUNT(bank) - first;
    Var *best[COUNT(bank)] = {0};
    int scores[COUNT(bank)] = {0};
    for (Var *v = fn->locals; v; v = v->next) {
        int score = -v->reg - 1;
        v->reg = 0;
        if (v->address_taken || score <= scores[limit - 1])
            continue;
        int i = limit - 1;
        while (i && score > scores[i - 1]) {
            best[i] = best[i - 1];
            scores[i] = scores[i - 1];
            --i;
        }
        best[i] = v;
        scores[i] = score;
    }
    for (int i = 0; i < limit && best[i]; i++)
        if (first + i < 3 || scores[i] > 2)
            best[i]->reg = bank[first + i];
    share_homes(fn);
}
