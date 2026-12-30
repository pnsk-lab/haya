#include "parse.h"

/* Binary operators use precedence climbing. Only casts, nested parentheses,
   and right-associative operators need recursion proportional to input depth. */
static void descend(Parser *p) {
    if (++p->depth > 512)
        error_tok(p->tok, "expression nesting too deep");
}

/* Iterative parsing still builds a left-deep tree for later passes. */
enum { MAX_CHAIN = 4096 };

/* Keep the two components separate. Forming the value as x + I*y would
   lose signed zero and could introduce a NaN when y is infinite. */
Node *complex_pair(Node *real, Node *imag, Token *where) {
    if (!floating(real->ty) || !floating(imag->ty))
        error_tok(where, "complex components must be real floating-point values");
    if (real->ty->kind != imag->ty->kind)
        error_tok(where, "complex components must have the same precision");
    Type *ty = complex_of(real->ty);
    Node *pair = node(N_COMPLEX, ty, where);
    pair->lhs = convert_assign(ty->base, real, where);
    pair->rhs = convert_assign(ty->base, imag, where);
    return pair;
}

Node *complex_part(Node *arg, bool imag, Token *where) {
    if (!arithmetic(arg->ty))
        error_tok(where, "'%s' requires an arithmetic operand", spelling(where));
    if (!is_complex(arg->ty)) {
        if (!imag)
            return arg;
        Type *ty = unqualified(arg->ty);
        Node *zero = floating(ty) ? real_num(0, ty, where) : num(0, ty, where);
        return evaluate(arg, NULL) ? zero : comma(arg, zero, where);
    }

    /* The C representation is two adjacent reals. Reusing the member
       machinery preserves lvalue status and const/volatile qualifiers. */
    Field *f = NEW(Field);
    f->ty = arg->ty->base;
    f->align = f->ty->align;
    f->offset = imag ? f->ty->size : 0;
    return member(arg, f, where);
}

static bool imag_suffix(char c) {
    return c == 'i' || c == 'I' || c == 'j' || c == 'J';
}

/* GNU accepts either order of the precision and imaginary suffixes.
   Decode a private view, leaving the original token for diagnostics. */
static Node *imag_literal(Token *t, bool reversed) {
    Token part = *t;
    part.len--;
    if (reversed) {
        char *s = copystr(t->text, (size_t)part.len);
        s[part.len - 1] = t->text[part.len];
        part.text = s;
    }
    Number n;
    decode_number(&part, &n);
    Type *ty = n.kind == LIT_FLOAT ? ty_float :
               n.kind == LIT_LDOUBLE ? ty_ldouble : ty_double;
    if (n.kind < LIT_FLOAT) {
        /* There are no integer complex types. Treat 2i as 2.0i, but
           don't accidentally accept an 'f' suffix as another hex digit. */
        if (reversed && (part.text[part.len - 1] | 32) == 'f')
            error_tok(t, "invalid suffix on integer constant");
        n.f = (long double)n.i;
    }
    return complex_pair(real_num(0, ty, t), real_num(n.f, ty, t), t);
}

static Node *literal(Token *t) {
    if (t->kind == TK_NUM && t->len >= 2) {
        char last = t->text[t->len - 1];
        if (imag_suffix(last))
            return imag_literal(t, false);
        if (((last | 32) == 'f' || (last | 32) == 'l') && imag_suffix(t->text[t->len - 2]))
            return imag_literal(t, true);
    }
    Number n;
    decode_number(t, &n);
    switch (n.kind) {
    case LIT_INT:     return num((int64_t)n.i, ty_int, t);
    case LIT_UINT:    return num((int64_t)n.i, ty_uint, t);
    case LIT_LONG:    return num((int64_t)n.i, ty_long, t);
    case LIT_ULONG:   return num((int64_t)n.i, ty_ulong, t);
    case LIT_LLONG:   return num((int64_t)n.i, ty_llong, t);
    case LIT_ULLONG:  return num((int64_t)n.i, ty_ullong, t);
    case LIT_UCHAR:   return num((int64_t)n.i, ty_uchar, t);
    case LIT_USHORT:  return num((int64_t)n.i, ty_ushort, t);
    case LIT_FLOAT:   return real_num(n.f, ty_float, t);
    case LIT_DOUBLE:  return real_num(n.f, ty_double, t);
    case LIT_LDOUBLE: return real_num(n.f, ty_ldouble, t);
    }
    error_tok(t, "unknown literal type");
}

static Node *function_name(Parser *p, Token *t) {
    Function *fn = p->fn;
    if (!fn)
        error_tok(t, "'%s' outside a function", spelling(t));
    if (!fn->func_name) {
        char *name = fn->var->name;
        StringLit s = { (unsigned char *)name, strlen(name) + 1, 1, false };
        Var *v = string_var(p, &s, t);
        Type *ch = copy_type(ty_char);
        ch->is_const = true;
        v->ty = array_of(ch, (int64_t)s.len);
        fn->func_name = v;
    }
    return ref_var(fn->func_name, t);
}

/* compatible() ignores outer qualifiers, which distinguish the types in
   the association list even though the controlling lvalue loses them. */
static bool association_matches(Type *a, Type *b) {
    return a->is_const == b->is_const && a->is_volatile == b->is_volatile &&
           a->is_restrict == b->is_restrict && a->is_atomic == b->is_atomic &&
           compatible(a, b);
}

static Node *generic_selection(Parser *p, Token *t) {
    expect(p, '(');
    Var *outer = p->fn ? p->fn->locals : NULL;
    p->unevaluated++;
    Node *control = assign_expr(p);
    p->unevaluated--;
    if (p->fn)
        p->fn->locals = outer;
    Type *ty = decayed(control->ty);
    Node *choice = NULL, *fallback = NULL;
    Var *choice_vars = NULL, *fallback_vars = NULL;
    Vec types = {0};

    /* Check all arms. Each starts with the same list of local variables:
       a compound literal in an unselected arm must not cost stack space.
       A selected lvalue or function is returned unchanged. */
    do {
        expect(p, ',');
        Token *start = p->tok;
        if (keyword(p, "default")) {
            if (fallback)
                error_tok(start, "duplicate default in generic selection");
            expect(p, ':');
            fallback = assign_expr(p);
            if (p->fn)
                fallback_vars = p->fn->locals;
        } else {
            Type *arm = type_name_at(p);
            if (arm->size < 0 || arm->kind == TY_VOID || arm->kind == TY_FUNC ||
                variably_modified(arm))
                error_tok(start, "generic association requires a complete, non-variable object type");
            for (int i = 0; i < types.len; i++)
                if (association_matches(types.data[i], arm))
                    error_tok(start, "duplicate type in generic selection");
            push(&types, arm);
            expect(p, ':');
            Node *value = assign_expr(p);
            if (association_matches(ty, arm)) {
                /* For instance int (*)[] matches int (*)[2] and int (*)[3],
                   although the two associations are mutually incompatible. */
                if (choice)
                    error_tok(start, "generic selection matches multiple associations");
                choice = value;
                if (p->fn)
                    choice_vars = p->fn->locals;
            }
        }
        if (p->fn)
            p->fn->locals = outer;
    } while (!eat(p, ')'));
    if (!choice && !fallback)
        error_tok(t, "no generic association matches '%s'", type_name(ty));
    if (p->fn)
        p->fn->locals = choice ? choice_vars : fallback_vars;
    return choice ? choice : fallback;
}

static Node *statement_expr(Parser *p, Token *t) {
    if (!p->fn)
        error_tok(t, "statement expression outside a function");
    Node *scope = block(p);
    expect(p, ')');
    Node *last = scope->body;
    while (last && last->next)
        last = last->next;
    /* A jump to a labeled final expression must still yield its value.
       Split "out: x;" into "out: ; x;" so later passes see the usual
       trailing expression, and leave chained labels in place. */
    if (last && last->kind == N_LABEL) {
        Node *label = last;
        while (label->lhs->kind == N_LABEL)
            label = label->lhs;
        if (label->lhs->kind == N_EXPR) {
            last->next = label->lhs;
            label->lhs = node(N_NOP, ty_void, label->tok);
            last = last->next;
        }
    }
    Type *ty = last && last->kind == N_EXPR && last->lhs ? last->lhs->ty : ty_void;
    Node *n = node(N_STMT_EXPR, ty, t);
    n->body = scope->body;
    n->rhs = scope->rhs; /* optional stack marker for a VLA in the block */
    return n;
}

static Node *primary(Parser *p) {
    Token *t = p->tok;
    switch (t->kind) {
    case TK_CHAR:
    case TK_NUM:
        p->tok++;
        return literal(t);
    case TK_STR: {
        StringLit s;
        p->tok = decode_string(t, &s);
        return ref_var(string_var(p, &s, t), t);
    }
    case '(': {
        p->tok++;
        if (p->tok->kind == '{')
            return statement_expr(p, t);
        Node *e = expression(p);
        expect(p, ')');
        return e;
    }
    case TK_ID: {
        if (t->text[0] == '_') {
            if (keyword(p, "_Generic"))
                return generic_selection(p, t);
            if (t->len > 2 && t->text[1] == '_') {
                if (keyword(p, "__func__") || keyword(p, "__FUNCTION__") ||
                    keyword(p, "__PRETTY_FUNCTION__"))
                    return function_name(p, t);
                Node *builtin = builtin_expr(p);
                if (builtin)
                    return builtin;
            }
        }
        p->tok++;
        Binding *b = lookup(p, t);
        if (!b) {
            if (reserved(t))
                error_tok(t, "expected expression before keyword '%s'", spelling(t));
            error_tok(t, "use of undeclared identifier '%s'", spelling(t));
        }
        if (b->is_enum)
            return num(b->enum_val, b->enum_ty ? b->enum_ty : ty_int, t);
        if (!b->var)
            error_tok(t, "expected expression before type name '%s'", spelling(t));
        return ref_var(b->var, t);
    }
    default:
        error_tok(t, "expected expression");
    }
}

static Node *default_argument(Node *arg) {
    if (integer(arg->ty))
        return unary(N_ADD, arg, arg->tok); /* includes narrow bit-fields */
    arg = decay(arg);
    if (arg->ty->kind == TY_FLOAT)
        return cast(arg, ty_double);
    if (arg->ty->kind == TY_VOID || arg->ty->size < 0)
        error_tok(arg->tok, "argument has incomplete type '%s'", type_name(arg->ty));
    return arg;
}

Node *parse_call(Parser *p, Node *callee) {
    Token *t = expect(p, '(');
    callee = decay(callee);
    if (callee->ty->kind != TY_PTR || callee->ty->base->kind != TY_FUNC)
        error_tok(t, "called expression of type '%s' is not a function", type_name(callee->ty));
    Type *fn = callee->ty->base;
    if (fn->base->size < 0 && fn->base->kind != TY_VOID)
        error_tok(t, "function returns incomplete type '%s'", type_name(fn->base));

    Node *call = node(N_CALL, fn->base, t);
    call->lhs = callee;
    Node **tail = &call->rhs;
    Param *param = fn->oldstyle ? NULL : fn->params;
    if (!eat(p, ')')) {
        do {
            Token *start = p->tok;
            Node *arg = assign_expr(p);
            if (param) {
                if (param->ty->size < 0)
                    error_tok(start, "parameter has incomplete type '%s'", type_name(param->ty));
                arg = convert_argument(p, param->ty, arg, start);
                param = param->next;
            } else {
                if (!fn->variadic && !fn->oldstyle)
                    error_tok(start, "too many arguments to function");
                arg = default_argument(arg);
            }
            *tail = arg;
            tail = &arg->next;
        } while (eat(p, ','));
        expect(p, ')');
    }
    if (param)
        error_tok(t, "too few arguments to function");
    *tail = NULL;
    return call;
}

static Node *increment(Node *arg, Token *t, bool post) {
    return update(t->kind == TK_INC ? N_ADD : N_SUB, arg, num(1, ty_int, t), post, t);
}

static Node *postfix(Parser *p, Node *e) {
    for (int chain = 0; ; chain++) {
        Token *t = p->tok;
        if (chain > MAX_CHAIN)
            error_tok(t - 1, "postfix expression too long");
        switch (t->kind) {
        case '(':
            e = parse_call(p, e);
            break;
        case '[': {
            p->tok++;
            Node *index = expression(p);
            expect(p, ']');
            e = unary(N_DEREF, binary(N_ADD, e, index, t), t);
            break;
        }
        case TK_ARROW:
        case '.': {
            p->tok++;
            if (t->kind == TK_ARROW)
                e = unary(N_DEREF, e, t);
            Token *name = ident(p);
            if (!aggregate(e->ty))
                error_tok(t, "member access requires a struct or union");
            if (e->ty->size < 0)
                error_tok(t, "member access on incomplete type '%s'", type_name(e->ty));
            Field *f = find_field(e->ty, name);
            if (!f)
                error_tok(name, "no member named '%s' in '%s'", spelling(name), type_name(e->ty));
            e = member(e, f, t);
            break;
        }
        case TK_INC:
        case TK_DEC:
            p->tok++;
            e = increment(e, t, true);
            break;
        default:
            return e;
        }
    }
}

static Type *parenthesized_type(Parser *p) {
    if (p->tok->kind != '(' || !starts_type(p, p->tok + 1))
        return NULL;
    p->tok++;
    Type *ty = type_name_at(p);
    expect(p, ')');
    return ty;
}

static Node *measure(Parser *p, Token *t, bool align) {
    Var *outer = p->fn ? p->fn->locals : NULL;
    Type *ty = parenthesized_type(p);
    Node *arg = NULL;
    if (!ty || p->tok->kind == '{') {
        /* sizeof (struct T){ ... }.field measures the postfix expression,
           even though it begins like the parenthesized type-name form. */
        p->unevaluated++;
        arg = ty ? postfix(p, compound_literal(p, ty, t)) : cast_expr(p);
        p->unevaluated--;
        if (arg->kind == N_MEMBER && arg->field->bitfield)
            error_tok(t, "cannot apply '%s' to a bit-field", spelling(t));
        ty = arg->ty;
    }

    bool runtime = !align && variably_sized(ty);
    if (!runtime && p->fn)
        p->fn->locals = outer;
    if (align) {
        int a = ty->align;
        if (ilp32() && (arg || !equal(t, "_Alignof")))
            a = preferred_align(ty);
        bool strict = opt.std && opt.std[0] == 'c' && equal(t, "_Alignof");
        if (strict && arg)
            error_tok(t, "_Alignof requires a type name");
        /* A declared object or member has an alignment even when its
           array bound is unknown, as with a flexible array member. */
        if (arg && arg->kind == N_VAR) {
            if (arg->var->align > a || (ilp32() && !arg->var->is_param && arg->var->align))
                a = arg->var->align;
        } else if (arg && arg->kind == N_MEMBER && arg->field->align) {
            a = arg->field->align;
        } else if (ty->size < 0 && (strict || (ty->kind != TY_VOID && ty->kind != TY_FUNC))) {
            error_tok(t, "cannot determine alignment of incomplete type '%s'", type_name(ty));
        }
        return num(a, size_type(), t);
    }

    if (!runtime)
        return size_expr(ty, t);
    /* Unlike a fixed-size operand, a VLA expression is evaluated. For a
       fresh type name establish each runtime dimension exactly once. */
    Node *before = arg;
    if (!arg && p->fn)
        before = setup_vla(p, ty, t);
    return comma(before, size_expr(ty, t), t);
}

static Node *prefix(Parser *p) {
    Token *t = p->tok;
    switch (t->kind) {
    case TK_AND: {
        /* At the start of an operand, GNU &&name takes the address of a
           statement label. Its definition may follow a static jump table. */
        if (opt.std && strncmp(opt.std, "gnu", 3))
            error_tok(t, "label addresses require GNU C");
        if (!p->fn)
            error_tok(t, "address of label outside a function");
        p->tok++;
        Label *label = statement_label(p, ident(p));
        if (!label->sym)
            label->sym = symbol(p->obj, format(".Llabel.%d", p->serial++), true);
        Node *e = node(N_LABEL_ADDR, pointer_to(ty_void), t);
        e->label = label;
        return e;
    }
    case '(': {
        Type *ty = parenthesized_type(p);
        if (!ty)
            break;
        if (p->tok->kind == '{')
            return postfix(p, compound_literal(p, ty, t));
        Node *before = p->fn && variably_modified(ty) ? setup_vla(p, ty, t) : NULL;
        Node *arg = cast_expr(p);
        Node *value = ty->kind == TY_UNION ? union_cast(p, ty, arg, t) : cast(arg, ty);
        return comma(before, value, t);
    }
    case TK_ID:
        if (t->text[0] == 's' && keyword(p, "sizeof"))
            return measure(p, t, false);
        if (t->text[0] == '_') {
            if (keyword(p, "_Alignof") || keyword(p, "__alignof__") || keyword(p, "__alignof"))
                return measure(p, t, true);
            if (keyword(p, "__extension__"))
                return cast_expr(p);
            if (keyword(p, "__real__") || keyword(p, "__real"))
                return complex_part(cast_expr(p), false, t);
            if (keyword(p, "__imag__") || keyword(p, "__imag"))
                return complex_part(cast_expr(p), true, t);
        }
        break;
    case TK_INC:
    case TK_DEC:
        p->tok++;
        return increment(cast_expr(p), t, false);
    case '&':
    case '*':
    case '+':
    case '-':
    case '!':
    case '~': {
        NodeKind op = t->kind == '&' ? N_ADDR : t->kind == '*' ? N_DEREF :
                      t->kind == '+' ? N_ADD  : t->kind == '-' ? N_NEG :
                      t->kind == '!' ? N_NOT  : N_BITNOT;
        p->tok++;
        return unary(op, cast_expr(p), t);
    }
    }
    return postfix(p, primary(p));
}

Node *cast_expr(Parser *p) {
    descend(p);
    Node *e = prefix(p);
    p->depth--;
    return e;
}

typedef struct {
    unsigned char precedence;
    unsigned char op;
} Operator;

/* All operators in the table are left-associative. Entry zero terminates
   a binary expression; assignment and conditional are handled separately. */
static const Operator operations[TK_OR + 1] = {
    [TK_OR] = {1, N_LOR},     [TK_AND] = {2, N_LAND},
    ['|'] = {3, N_BITOR},     ['^'] = {4, N_BITXOR},    ['&'] = {5, N_BITAND},
    [TK_EQ] = {6, N_EQ},      [TK_NE] = {6, N_NE},
    ['<'] = {7, N_LT},        ['>'] = {7, N_GT},
    [TK_LE] = {7, N_LE},      [TK_GE] = {7, N_GE},
    [TK_SHL] = {8, N_SHL},    [TK_SHR] = {8, N_SHR},
    ['+'] = {9, N_ADD},       ['-'] = {9, N_SUB},
    ['*'] = {10, N_MUL},      ['/'] = {10, N_DIV},      ['%'] = {10, N_MOD}
};

static Node *binary_expr(Parser *p, int min) {
    Node *lhs = cast_expr(p);
    int chain = 0;
    while (p->tok->kind <= TK_OR) {
        Token *t = p->tok;
        const Operator *op = &operations[t->kind];
        if (op->precedence < min)
            break;
        if (++chain > MAX_CHAIN)
            error_tok(t, "binary expression too long");
        p->tok++;
        Node *rhs = binary_expr(p, op->precedence + 1);
        lhs = binary(op->op, lhs, rhs, t);
    }
    return lhs;
}

Node *cond_expr(Parser *p) {
    Node *test = binary_expr(p, 1);
    Token *t = p->tok;
    if (!eat(p, '?'))
        return test;
    descend(p);
    Node *yes;
    if (eat(p, ':')) {
        /* GNU omitted middle operand. Keep the original value, rather
           than the boolean result, and never re-evaluate side effects. */
        test = decay(test);
        if (!scalar(test->ty))
            error_tok(test->tok, "expected scalar expression, got '%s'", type_name(test->ty));
        Constant c;
        if (!p->fn || evaluate(test, &c)) {
            yes = test;
        } else {
            Var *tmp = local_var(p, NULL, unqualified(test->ty));
            yes = ref_var(tmp, t);
            test = assignment(ref_var(tmp, t), test, t, true);
        }
    } else {
        yes = expression(p);
        expect(p, ':');
    }
    Node *no = cond_expr(p);
    p->depth--;
    return conditional(test, yes, no, t);
}

Node *assign_expr(Parser *p) {
    Node *lhs = cond_expr(p);
    Token *t = p->tok;
    NodeKind op;
    switch (t->kind) {
    case '=':       op = N_ASSIGN; break;
    case TK_ADD_EQ: op = N_ADD;    break;
    case TK_SUB_EQ: op = N_SUB;    break;
    case TK_MUL_EQ: op = N_MUL;    break;
    case TK_DIV_EQ: op = N_DIV;    break;
    case TK_MOD_EQ: op = N_MOD;    break;
    case TK_AND_EQ: op = N_BITAND; break;
    case TK_OR_EQ:  op = N_BITOR;  break;
    case TK_XOR_EQ: op = N_BITXOR; break;
    case TK_SHL_EQ: op = N_SHL;    break;
    case TK_SHR_EQ: op = N_SHR;    break;
    default:
        return lhs;
    }
    p->tok++;
    descend(p);
    Node *rhs = assign_expr(p);
    p->depth--;
    return op == N_ASSIGN ? assignment(lhs, rhs, t, false) : update(op, lhs, rhs, false, t);
}

Node *expression(Parser *p) {
    Node *e = assign_expr(p);
    int chain = 0;
    while (p->tok->kind == ',') {
        Token *t = p->tok++;
        if (++chain > MAX_CHAIN)
            error_tok(t, "comma expression too long");
        e = comma(e, assign_expr(p), t);
    }
    return e;
}
