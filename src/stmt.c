#include "parse.h"

/* A variably modified declaration starts a new lifetime, even for typedefs
   and pointers which do not allocate storage. A jump may unwind this chain
   but cannot skip an initializer on its way into it. */
typedef struct VlaScope VlaScope;
struct VlaScope {
    VlaScope *prev;
    Var *saved;
    Var *object, *cleanup;
    bool statement_expression;
};

typedef struct GotoUse GotoUse;
struct GotoUse {
    GotoUse *next;
    Node *jump;
    VlaScope *from;
};

void mark_vla(Parser *p, Node *allocation) {
    VlaScope *s = NEW(VlaScope);
    s->prev = p->vla;
    p->vla = s;
    if (allocation) {
        s->saved = local_var(p, NULL, size_type());
        s->saved->address_taken = true;
        allocation->rhs = ref_var(s->saved, allocation->tok);
    }
}

/* Cleanup functions use the same lifetime boundaries as automatic VLA
   storage. Bind the name here, before leaving the declaration's scope. */
void mark_cleanup(Parser *p, Var *v, Token *name) {
    Binding *b = lookup(p, name);
    Var *fn = b ? b->var : NULL;
    if (!fn || fn->ty->kind != TY_FUNC)
        error_tok(name, "cleanup argument must name a function");
    Param *arg = fn->ty->params;
    if (!fn->ty->oldstyle && (!arg || arg->next || arg->ty->kind != TY_PTR))
        error_tok(name, "cleanup function must accept an object pointer");
    if (arg && arg->ty->base->kind != TY_VOID && !compatible(arg->ty->base, v->ty))
        error_tok(name, "incompatible pointer type for cleanup of '%s'", v->name);
    mark_vla(p, NULL);
    p->vla->object = v;
    p->vla->cleanup = fn;
    v->address_taken = true;
}

/* Each control-flow edge gets distinct nodes. A later inliner may mutate
   one call without affecting the other exits from the same lifetime. */
static Node *cleanups(VlaScope *from, VlaScope *to, Token *at) {
    Node *result = NULL;
    for (VlaScope *s = from; s && s != to; s = s->prev) {
        if (!s->cleanup)
            continue;
        Var *fn = s->cleanup;
        Node *call = node(N_CALL, fn->ty->base, at);
        call->lhs = decay(ref_var(fn, at));
        call->rhs = unary(N_ADDR, ref_var(s->object, at), at);
        if (fn->ty->params)
            call->rhs = convert_assign(fn->ty->params->ty, call->rhs, at);
        result = comma(result, cast(call, ty_void), at);
    }
    return result;
}

static Node *cleanup_stmt(Node *calls, Token *at) {
    if (!calls) return NULL;
    Node *s = node(N_EXPR, ty_void, at);
    s->lhs = calls;
    return s;
}

/* Evaluate a return value or GNU statement-expression result before
   destructors can change its storage, including for aggregate values. */
static Node *preserve_value(Parser *p, Node *value, Node *calls, Token *at) {
    if (!calls)
        return value;
    if (!value || value->ty->kind == TY_VOID)
        return comma(value, calls, at);
    Var *tmp = local_var(p, NULL, unqualified(value->ty));
    Node *save = assignment(ref_var(tmp, at), value, at, true);
    return comma(save, comma(calls, ref_var(tmp, at), at), at);
}

/* Restore just the outermost crossed allocation. */
static Node *unwind(VlaScope *from, VlaScope *to, Token *at) {
    Var *saved = NULL;
    for (; from != to; from = from->prev) {
        if (!from && to && to->statement_expression)
            error_tok(at, "jump into a statement expression");
        if (!from)
            error_tok(at, "jump into the scope of a variably modified declaration");
        if (from->saved)
            saved = from->saved;
    }
    return saved ? ref_var(saved, at) : NULL;
}

static void exit_jump(Node *n, VlaScope *from, VlaScope *to) {
    n->rhs = unwind(from, to, n->tok);
    Node *calls = cleanups(from, to, n->tok);
    if (!calls)
        return;
    Node *jump = node(n->kind, ty_void, n->tok);
    *jump = *n;
    jump->next = NULL;
    n->kind = N_BLOCK;
    n->rhs = NULL;
    n->body = cleanup_stmt(calls, n->tok);
    n->body->next = jump;
}

static bool extensions(void) {
    return !opt.std || !strncmp(opt.std, "gnu", 3);
}

void static_assertion(Parser *p) {
    Token *t = p->tok++;
    expect(p, '(');
    bool value = const_truth(p);
    char *message = NULL;
    if (eat(p, ',')) {
        Token *start = p->tok;
        if (start->kind != TK_STR)
            error_tok(start, "expected a string literal as static assertion message");
        StringLit s;
        p->tok = decode_string(start, &s);
        message = s.width == 1 ? (char *)s.data : spelling(start);
    } else if (!extensions() && strcmp(opt.std, "c23") && strcmp(opt.std, "c2x")) {
        error_tok(p->tok, "expected a static assertion message");
    }
    expect(p, ')');
    expect(p, ';');
    if (!value) {
        if (message)
            error_tok(t, "static assertion failed: %s", message);
        error_tok(t, "static assertion failed");
    }
}

static Node *statement(Parser *p);
static Node *ordinary_block(Parser *p);

/* Look past GNU attributes without consuming a following asm statement.
   Leave attributes on declarations for specifiers(). */
static Token *attribute_end(Token *t) {
    while (t->kind == TK_ID && t->text[0] == '_' &&
           (equal(t, "__attribute__") || equal(t, "__attribute")) &&
           t[1].kind == '(' && t[2].kind == '(') {
        ++t;
        int depth = 0;
        do {
            if (t->kind == TK_EOF)
                error_tok(t, "unterminated attribute");
            if (t->kind == '(') depth++;
            if (t->kind == ')') depth--;
            t++;
        } while (depth);
    }
    return t;
}

static bool null_attribute(Token *t) {
    return t->kind == TK_ID && attribute_end(t)->kind == ';';
}

static Node *expr_statement(Parser *p) {
    Node *n = node(N_EXPR, ty_void, p->tok);
    n->lhs = decay(expression(p));
    expect(p, ';');
    return n;
}

static bool named_label(Token *t) {
    return t->kind == TK_ID && t[1].kind == ':' && !reserved(t);
}

static Node *parenthesized(Parser *p);

/* A local GNU label shadows a function label only for the containing
   block. Keep label identities alive for goto fixups after leaving it. */
typedef struct LocalLabel LocalLabel;
struct LocalLabel {
    Token *name;
    Label *previous;
    LocalLabel *next;
};

static LocalLabel *local_labels(Parser *p) {
    LocalLabel *locals = NULL;
    Map declared = {0};
    for (;;) {
        while (pragma_token(p->tok))
            handle_pragma(p);
        if (!keyword(p, "__label__"))
            break;
        do {
            Token *name = ident(p);
            LocalLabel *l = NEW(LocalLabel);
            if (map_setn(&declared, name->text, (size_t)name->len, name))
                error_tok(name, "duplicate local label '%s'", spelling(name));
            l->name = name;
            l->previous = map_setn(&p->fn->labels, name->text, (size_t)name->len, NEW(Label));
            l->next = locals;
            locals = l;
        } while (eat(p, ','));
        expect(p, ';');
    }
    return locals;
}

Label *statement_label(Parser *p, Token *name) {
    Function *fn = p->fn;
    if (!fn)
        error_tok(name, "label reference outside a function");
    Label *label = map_getn(&fn->labels, name->text, (size_t)name->len);
    if (!label) {
        label = NEW(Label);
        map_setn(&fn->labels, name->text, (size_t)name->len, label);
    }
    if (!label->tok) {
        label->tok = name;
        push(&fn->label_list, label);
    }
    return label;
}

static void record_jump(Parser *p, Node *n) {
    GotoUse *use = NEW(GotoUse);
    use->next = p->gotos;
    use->jump = n;
    use->from = p->vla;
    p->gotos = use;
}

static Label *internal_label(Token *t) {
    Label *label = NEW(Label);
    label->tok = t;
    label->defined = true;
    return label;
}

static Node *goto_statement(Parser *p, Token *t) {
    if (extensions() && eat(p, '*')) {
        for (VlaScope *s = p->vla; s; s = s->prev)
            if (s->cleanup)
                error_tok(t, "indirect goto across a cleanup lifetime is unsupported");
        Node *n = node(N_INDIRECT_GOTO, ty_void, t);
        n->lhs = decay(expression(p));
        if (n->lhs->ty->kind != TY_PTR)
            error_tok(t, "indirect goto requires a pointer");
        expect(p, ';');
        return n;
    }
    Node *n = node(N_GOTO, ty_void, t);
    n->label = statement_label(p, ident(p));
    expect(p, ';');
    record_jump(p, n);
    return n;
}

bool asm_keyword(Token *t) {
    if (t->kind != TK_ID)
        return false;
    if (t->text[0] == '_')
        return equal(t, "__asm__") || equal(t, "__asm");
    return t->text[0] == 'a' && equal(t, "asm") && extensions();
}

static char *asm_string(Parser *p) {
    Token *t = p->tok;
    if (t->kind != TK_STR)
        error_tok(t, "expected a string literal in asm");
    StringLit s;
    p->tok = decode_string(t, &s);
    if (s.width != 1 || memchr(s.data, 0, s.len - 1))
        error_tok(t, "asm requires a narrow string without embedded NUL");
    return (char *)s.data;
}

void file_asm(Parser *p) {
    if (!opt.assembly && !opt.syntax_only)
        push(&p->asm_origins, p->tok);
    p->tok++;
    expect(p, '(');
    char *text = asm_string(p);
    expect(p, ')');
    expect(p, ';');
    push(&p->obj->file_asm, text);
}

/* A matching input constraint names an earlier output. Check the reference
   here, without interpreting target-specific register classes. */
static void asm_matches(Token *where, char *constraint, Map *names, int outputs) {
    for (char *s = constraint; s; ) {
        s += strspn(s, "%?!*^$ \t");
        if (*s == '[') {
            char *end = strchr(++s, ']');
            if (!end)
                error_tok(where, "unterminated asm operand name");
            char *out = map_getn(names, s, (size_t)(end - s));
            if (!out || !strpbrk(out, "=+"))
                error_tok(where, "unknown asm output '%.*s'", (int)(end - s), s);
            s = end + 1;
        } else if (*s >= '0' && *s <= '9') {
            unsigned index = 0;
            do {
                index = index * 10 + (unsigned)(*s++ - '0');
                if (index >= (unsigned)outputs)
                    error_tok(where, "asm matching constraint references a missing output");
            } while (*s >= '0' && *s <= '9');
        }
        s = strchr(s, ',');
        if (s) s++;
    }
}

/* Keep constraints, including alternatives and ties, intact for selection.
   Memory operands need the original lvalue, particularly for arrays. */
static void asm_operand(Parser *p, Buf *operands, Map *names, bool output, int outputs) {
    AsmOperand o = {0};
    Token *name = NULL;
    if (eat(p, '[')) {
        name = ident(p);
        o.name = spelling(name);
        expect(p, ']');
    }
    Token *t = p->tok;
    o.constraint = asm_string(p);
    bool writable = strpbrk(o.constraint, "=+") != NULL;
    if (output != writable)
        error_tok(t, output ? "asm output constraint requires '=' or '+'"
                            : "asm input constraint cannot contain '=' or '+'");
    if (!output)
        asm_matches(t, o.constraint, names, outputs);
    if (name && map_set(names, o.name, o.constraint))
        error_tok(name, "duplicate asm operand name '%s'", o.name);
    bool memory = strpbrk(o.constraint, "moV") != NULL;
    o.expr = parenthesized(p);
    if (output) {
        if (o.expr->kind == N_CAST && compatible(o.expr->ty, o.expr->lhs->ty))
            o.expr = o.expr->lhs;
        if (!lvalue(o.expr) || o.expr->ty->is_const)
            error_tok(t, "asm output requires a modifiable lvalue");
    } else if (!memory && (o.expr->ty->kind == TY_ARRAY || o.expr->ty->kind == TY_FUNC)) {
        o.expr = decay(o.expr);
    }
    if (output || memory) {
        Node *base = o.expr;
        while (base->kind == N_MEMBER)
            base = base->lhs;
        if (base->kind == N_COMPOUND)
            base = base->rhs;
        if (base->kind == N_VAR)
            base->var->address_taken = true;
    }
    append(operands, &o, sizeof(o));
}

static int asm_operands(Parser *p, Buf *operands, Map *names, bool output) {
    if (p->tok->kind == ':' || p->tok->kind == ')')
        return 0;
    int outputs = (int)(operands->len / sizeof(AsmOperand));
    int count = 0;
    do {
        asm_operand(p, operands, names, output, outputs);
        count++;
    } while (eat(p, ','));
    return count;
}

static void asm_targets(Parser *p, Node *n) {
    InlineAsm *a = n->assembly;
    Buf targets = {0};
    Map names = {0};
    do {
        Token *name = ident(p);
        AsmTarget target;
        target.name = spelling(name);
        if (map_set(&names, target.name, name))
            error_tok(name, "duplicate asm goto label '%s'", target.name);
        target.label = statement_label(p, name);
        append(&targets, &target, sizeof(target));
        a->nlabels++;
    } while (eat(p, ','));
    a->labels = (AsmTarget *)targets.data;
    record_jump(p, n);
}

static Node *asm_statement(Parser *p) {
    Token *t = p->tok++;
    Node *n = node(N_ASM, ty_void, t);
    InlineAsm *a = NEW(InlineAsm);
    n->assembly = a;
    p->fn->has_asm = true;
    while (p->tok->kind == TK_ID) {
        Token *qual = p->tok;
        bool *flag;
        if (keyword(p, "volatile") || keyword(p, "__volatile") || keyword(p, "__volatile__"))
            flag = &a->is_volatile;
        else if (keyword(p, "inline") || keyword(p, "__inline") || keyword(p, "__inline__"))
            flag = &a->is_inline;
        else if (keyword(p, "goto"))
            flag = &a->is_goto;
        else
            error_tok(qual, "unknown asm qualifier '%s'", spelling(qual));
        if (*flag)
            error_tok(qual, "duplicate asm qualifier '%s'", spelling(qual));
        *flag = true;
    }

    expect(p, '(');
    a->text = asm_string(p);
    if (opt.optimize && opt.assembly && *a->text)
        push(&p->asm_templates, a->text);
    if (eat(p, ':')) {
        a->extended = true;
        Buf operands = {0};
        Map names = {0};
        a->outputs = asm_operands(p, &operands, &names, true);
        if (eat(p, ':')) {
            a->inputs = asm_operands(p, &operands, &names, false);
            if (eat(p, ':')) {
                if (p->tok->kind != ')' && p->tok->kind != ':') {
                    do {
                        push(&a->clobbers, asm_string(p));
                    } while (eat(p, ','));
                }
                if (a->is_goto && eat(p, ':'))
                    asm_targets(p, n);
            }
        }
        a->operands = (AsmOperand *)operands.data;
    }
    if (a->is_goto && !a->nlabels)
        error_tok(t, "asm goto requires a list of target labels");
    if (!a->outputs || a->is_goto)
        a->is_volatile = true;
    expect(p, ')');
    expect(p, ';');
    return n;
}

static Node *return_statement(Parser *p, Token *t) {
    Type *to = p->fn->var->ty->base;
    p->fn->has_return = true;
    Node *n = node(N_RETURN, ty_void, t);
    if (eat(p, ';')) {
        if (to->kind != TY_VOID)
            error_tok(t, "return without a value in a non-void function");
    } else {
        Node *value = expression(p);
        if (to->kind == TY_VOID) {
            if (value->ty->kind != TY_VOID || !extensions())
                error_tok(t, "return with a value in a void function");
            n->lhs = value;
        } else {
            n->lhs = convert_assign(to, value, t);
        }
        expect(p, ';');
    }
    n->lhs = preserve_value(p, n->lhs, cleanups(p->vla, NULL, t), t);
    return n;
}

/* Each selection and iteration statement and its associated substatements
   introduce block scopes. In particular, tags or enum constants defined by
   a condition are visible only through the end of the construct. */
static Node *scoped_statement(Parser *p) {
    if (p->tok->kind == '{')
        return statement(p);
    VlaScope *before = p->vla;
    enter_scope(p);
    Node *n = statement(p);
    if (p->vla != before) {
        /* GNU labels can precede declarations even in a non-braced arm. */
        Node *wrapper = node(N_BLOCK, ty_void, n->tok);
        wrapper->body = n;
        n->next = cleanup_stmt(cleanups(p->vla, before, n->tok), n->tok);
        wrapper->rhs = unwind(p->vla, before, n->tok);
        p->vla = before;
        n = wrapper;
    }
    leave_scope(p);
    return n;
}

static Node *parenthesized(Parser *p) {
    expect(p, '(');
    Node *n = expression(p);
    expect(p, ')');
    return n;
}

static Node *if_statement(Parser *p, Token *t) {
    Node *n = node(N_IF, ty_void, t);
    enter_scope(p);
    n->ctrl->cond = truth(parenthesized(p));
    n->ctrl->then = scoped_statement(p);
    if (keyword(p, "else"))
        n->ctrl->els = scoped_statement(p);
    leave_scope(p);
    return n;
}

static Node *loop_body(Parser *p) {
    VlaScope *brk = p->break_vla, *cont = p->continue_vla;
    p->break_vla = p->continue_vla = p->vla;
    p->loops++;
    Node *body = scoped_statement(p);
    p->loops--;
    p->break_vla = brk;
    p->continue_vla = cont;
    return body;
}

static Node *for_statement(Parser *p, Token *t) {
    Node *n = node(N_FOR, ty_void, t);
    VlaScope *before = p->vla;
    enter_scope(p);
    expect(p, '(');
    if (starts_type(p, p->tok))
        n->ctrl->init = local_declaration(p, !extensions());
    else if (!eat(p, ';'))
        n->ctrl->init = expr_statement(p);
    if (!eat(p, ';')) {
        n->ctrl->cond = truth(expression(p));
        expect(p, ';');
    }
    if (!eat(p, ')')) {
        n->ctrl->inc = decay(expression(p));
        expect(p, ')');
    }
    n->body = loop_body(p);
    Node *calls = cleanups(p->vla, before, t);
    if (calls) {
        Node *wrapper = node(N_BLOCK, ty_void, t);
        wrapper->body = n;
        n->next = cleanup_stmt(calls, t);
        n = wrapper;
    }
    n->rhs = unwind(p->vla, before, t);
    p->vla = before;
    leave_scope(p);
    return n;
}

static Node *while_statement(Parser *p, Token *t, bool post) {
    Node *n = node(post ? N_DO : N_FOR, ty_void, t);
    enter_scope(p);
    if (post) {
        n->body = loop_body(p);
        if (!keyword(p, "while"))
            error_tok(p->tok, "expected 'while' after 'do' body");
        n->ctrl->cond = truth(parenthesized(p));
        expect(p, ';');
    } else {
        n->ctrl->cond = truth(parenthesized(p));
        n->body = loop_body(p);
    }
    leave_scope(p);
    return n;
}

static bool less(int64_t a, int64_t b, bool uns) {
    return uns ? (uint64_t)a < (uint64_t)b : a < b;
}

/* Sort the dispatch list independently of source order. This keeps
   duplicate detection O(n log n) including for GNU case ranges. */
static Node *sort_cases(Node *head, bool uns) {
    if (!head || !head->arm->next)
        return head;
    Node *slow = head, *fast = head->arm->next;
    while (fast && fast->arm->next) {
        slow = slow->arm->next;
        fast = fast->arm->next->arm->next;
    }
    Node *right = slow->arm->next;
    slow->arm->next = NULL;
    Node *a = sort_cases(head, uns), *b = sort_cases(right, uns);
    Node **tail = &head;
    while (a && b) {
        if (less(a->arm->lo, b->arm->lo, uns)) {
            *tail = a;
            a = a->arm->next;
        } else {
            *tail = b;
            b = b->arm->next;
        }
        tail = &(*tail)->arm->next;
    }
    *tail = a ? a : b;
    return head;
}

/* Labels were prepended. For ascending, disjoint source ranges we can
   validate and reverse the list in one pass with no sorting. */
static Node *checked_cases(Node *head, bool uns) {
    Node *tail = head, *ordered = NULL;
    while (head && (!ordered || less(head->arm->hi, ordered->arm->lo, uns))) {
        Node *next = head->arm->next;
        head->arm->next = ordered;
        ordered = head;
        head = next;
    }
    if (!head)
        return ordered;

    /* Rejoin the reversed prefix and the unsorted remainder. */
    tail->arm->next = head;
    ordered = sort_cases(ordered, uns);
    for (Node *a = ordered; a->arm->next; a = a->arm->next) {
        Node *b = a->arm->next;
        if (!less(a->arm->hi, b->arm->lo, uns))
            error_tok(a->tok > b->tok ? a->tok : b->tok, "duplicate or overlapping case value");
    }
    return ordered;
}

static Node *switch_statement(Parser *p, Token *t) {
    Node *n = node(N_SWITCH, ty_void, t);
    enter_scope(p);
    Node *value = parenthesized(p);
    if (!integer(value->ty))
        error_tok(value->tok, "switch requires an integer expression");
    n->ctrl->cond = unary(N_ADD, value, value->tok); /* integer promotions */
    if (n->ctrl->cond->ty->size > 8)
        error_tok(value->tok, "switch on integers wider than 64 bits is not supported");

    Node *prev = p->sw;
    VlaScope *brk = p->break_vla, *sw = p->switch_vla;
    p->sw = n;
    p->break_vla = p->switch_vla = p->vla;
    n->body = scoped_statement(p);
    p->sw = prev;
    p->break_vla = brk;
    p->switch_vla = sw;
    leave_scope(p);

    n->ctrl->cases = checked_cases(n->ctrl->cases, n->ctrl->cond->ty->is_unsigned);
    return n;
}

static int64_t case_value(Parser *p, Type *to) {
    Token *t = p->tok;
    int64_t value = const_expr(p);
    if (to->size == 4)
        return to->is_unsigned ? (int64_t)(uint32_t)value : (int32_t)value;
    if (to->size != 8)
        error_tok(t, "invalid promoted switch type");
    return value;
}

static Node *case_label(Parser *p, Token *t, bool is_default) {
    Node *sw = p->sw;
    if (!sw)
        error_tok(t, "'%s' outside a switch", spelling(t));
    if (p->vla != p->switch_vla && p->vla && p->vla->statement_expression)
        error_tok(t, "switch jumps into a statement expression");
    if (p->vla != p->switch_vla)
        error_tok(t, "switch jumps into the scope of a variably modified declaration");
    Node *n = node(N_CASE, ty_void, t);
    n->arm->target = internal_label(t);
    if (is_default) {
        if (sw->ctrl->defcase)
            error_tok(t, "duplicate default label");
        sw->ctrl->defcase = n;
    } else {
        Type *ty = sw->ctrl->cond->ty;
        n->arm->lo = n->arm->hi = case_value(p, ty);
        if (eat(p, TK_ELLIPSIS)) {
            if (!extensions())
                error_tok(t, "case ranges require GNU mode");
            n->arm->hi = case_value(p, ty);
            if (less(n->arm->hi, n->arm->lo, ty->is_unsigned))
                error_tok(t, "empty case range");
        }
        n->arm->next = sw->ctrl->cases;
        sw->ctrl->cases = n;
    }
    expect(p, ':');
    return n;
}

static Node *named_label_node(Parser *p, Token *name) {
    Label *label = statement_label(p, name);
    if (label->defined)
        error_tok(name, "duplicate label '%s'", spelling(name));
    label->defined = true;
    label->vla = p->vla;
    Node *n = node(N_LABEL, ty_void, name);
    n->label = label;
    p->tok += 2;
    return n;
}

static Node *unlabeled(Parser *p) {
    Token *t = p->tok;
    if (t->kind == '{')
        return ordinary_block(p);
    if (eat(p, ';'))
        return node(N_NOP, ty_void, t);
    if (t->kind == TK_ID) {
        switch (t->text[0]) {
        case 'a':
        case '_':
            if (asm_keyword(t)) return asm_statement(p);
            break;
        case 'b':
            if (keyword(p, "break")) {
                if (!p->loops && !p->sw)
                    error_tok(t, "'break' outside a loop or switch");
                Node *n = node(N_BREAK, ty_void, t);
                exit_jump(n, p->vla, p->break_vla);
                expect(p, ';');
                return n;
            }
            break;
        case 'c':
            if (keyword(p, "continue")) {
                if (!p->loops)
                    error_tok(t, "'continue' outside a loop");
                Node *n = node(N_CONTINUE, ty_void, t);
                exit_jump(n, p->vla, p->continue_vla);
                expect(p, ';');
                return n;
            }
            break;
        case 'd':
            if (keyword(p, "do")) return while_statement(p, t, true);
            break;
        case 'f':
            if (keyword(p, "for")) return for_statement(p, t);
            break;
        case 'g':
            if (keyword(p, "goto")) return goto_statement(p, t);
            break;
        case 'i':
            if (keyword(p, "if")) return if_statement(p, t);
            break;
        case 'r':
            if (keyword(p, "return")) return return_statement(p, t);
            break;
        case 's':
            if (keyword(p, "switch")) return switch_statement(p, t);
            break;
        case 'w':
            if (keyword(p, "while")) return while_statement(p, t, false);
            break;
        }
    }
    return expr_statement(p);
}

static Node *statement(Parser *p) {
    if (++p->depth > 512)
        error_tok(p->tok, "statement nesting too deep");
    Node *head = NULL;
    Node **tail = &head;
    /* Consecutive labels should consume no recursion depth. */
    while (p->tok->kind == TK_ID || pragma_token(p->tok)) {
        Token *t = p->tok;
        if (pragma_token(t)) {
            handle_pragma(p);
            continue;
        }
        if (t->text[0] == 'c' && keyword(p, "case"))
            *tail = case_label(p, t, false);
        else if (t->text[0] == 'd' && keyword(p, "default"))
            *tail = case_label(p, t, true);
        else if (named_label(t))
            *tail = named_label_node(p, t);
        else
            break;
        tail = &(*tail)->lhs;
        Token *after = attribute_end(p->tok);
        if (after != p->tok && extensions() && !starts_type(p, after))
            p->tok = after;
    }
    if (null_attribute(p->tok)) {
        attributes(p, NULL);
        *tail = node(N_NOP, ty_void, expect(p, ';'));
    } else if (head && extensions() && p->tok->kind == '}') {
        *tail = node(N_NOP, ty_void, p->tok);
    } else if (head && extensions() && starts_type(p, p->tok)) {
        Token *t = p->tok;
        *tail = local_declaration(p, false);
        if (!*tail)
            *tail = node(N_NOP, ty_void, t);
        else if ((*tail)->kind == N_EXPR) {
            /* A labeled declaration ends a GNU statement expression
               without contributing the value of its initializer. */
            Node *init = *tail;
            *tail = node(N_BLOCK, ty_void, t);
            (*tail)->body = init;
        }
    } else {
        *tail = unlabeled(p);
    }
    p->depth--;
    return head;
}

static Node *compound(Parser *p, bool expression_result) {
    Token *t = expect(p, '{');
    LocalLabel *locals = NULL;
    if (pragma_token(p->tok) || (p->tok->kind == TK_ID && p->tok->text[0] == '_'))
        locals = local_labels(p);
    VlaScope *before = p->vla;
    Node *block_node = node(N_BLOCK, ty_void, t);
    Node **tail = &block_node->body;
    bool ends_declaration = false;
    while (!eat(p, '}')) {
        Token *start = p->tok;
        if (start->kind == TK_EOF)
            error_tok(start, "expected '}' at end of block");
        if (pragma_token(start)) {
            handle_pragma(p);
            continue;
        }
        if (start->kind == TK_ID && start->text[0] == '_' && equal(start, "_Static_assert")) {
            static_assertion(p);
            continue;
        }
        ends_declaration = !named_label(start) && starts_type(p, start) && !null_attribute(start);
        if (ends_declaration)
            *tail = local_declaration(p, false);
        else
            *tail = statement(p);
        if (*tail)
            tail = &(*tail)->next;
    }
    /* A declaration can lower to N_EXPR. It does not supply a value for
       a GNU statement expression whose last item is that declaration. */
    if (ends_declaration && block_node->body) {
        *tail = node(N_NOP, ty_void, p->tok - 1);
        tail = &(*tail)->next;
    }
    Node *calls = cleanups(p->vla, before, t);
    if (calls) {
        Node *last = expression_result ? block_node->body : NULL;
        while (last && last->next)
            last = last->next;
        while (last && last->kind == N_LABEL)
            last = last->lhs;
        if (last && last->kind == N_EXPR)
            last->lhs = preserve_value(p, last->lhs, calls, t);
        else
            *tail = cleanup_stmt(calls, t);
    }
    block_node->rhs = unwind(p->vla, before, t);
    p->vla = before;
    for (LocalLabel *l = locals; l; l = l->next)
        map_setn(&p->fn->labels, l->name->text, (size_t)l->name->len, l->previous);
    return block_node;
}

static Node *ordinary_block(Parser *p) {
    enter_scope(p);
    Node *n = compound(p, false);
    leave_scope(p);
    return n;
}

/* A GNU statement expression allows jumps out but never in. Model this
   with the same lexical boundary check used for variable length arrays. */
Node *block(Parser *p) {
    VlaScope *before = p->vla;
    mark_vla(p, NULL);
    p->vla->statement_expression = true;
    enter_scope(p);
    Node *n = compound(p, true);
    leave_scope(p);
    p->vla = before;
    return n;
}

/* Different branches of a single asm goto can leave different VLA
   lifetimes. Redirect only those edges through a restore and C goto;
   normal fallthrough skips the cleanup paths. */
static void fix_asm_edges(Node *n, VlaScope *from) {
    InlineAsm *a = n->assembly;
    Node *end = NULL;
    for (int i = 0; i < a->nlabels; i++) {
        Label *target = a->labels[i].label;
        if (!target->defined)
            continue; /* diagnosed with ordinary missing labels */
        Node *jump = node(N_GOTO, ty_void, n->tok);
        jump->label = target;
        exit_jump(jump, from, target->vla);
        if (jump->kind == N_GOTO && !jump->rhs)
            continue;
        if (!end) {
            end = node(N_LABEL, ty_void, n->tok);
            end->label = internal_label(n->tok);
            end->lhs = node(N_NOP, ty_void, n->tok);
            Node *skip = node(N_GOTO, ty_void, n->tok);
            skip->label = end->label;
            skip->next = end;
            n->kind = N_BLOCK;
            n->body = node(N_ASM, ty_void, n->tok);
            n->body->assembly = a;
            n->body->next = skip;
        }
        Node *edge = node(N_LABEL, ty_void, n->tok);
        edge->label = internal_label(n->tok);
        a->labels[i].label = edge->label;
        edge->lhs = jump;
        edge->next = n->body->next->next;
        n->body->next->next = edge;
    }
}

Node *function_block(Parser *p) {
    Node *n = compound(p, false);
    for (GotoUse *use = p->gotos; use; use = use->next) {
        Node *jump = use->jump;
        if (jump->kind == N_ASM)
            fix_asm_edges(jump, use->from);
        else if (jump->label->defined)
            exit_jump(jump, use->from, jump->label->vla);
    }
    p->gotos = NULL;
    return n;
}
