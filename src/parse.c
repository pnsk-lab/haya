#include "parse.h"

struct Scope {
    Scope *outer;
    Map names;
    Map tags;
    struct HomeScope space;
};

bool eat(Parser *p, int kind) {
    if (p->tok->kind != kind)
        return false;
    p->tok++;
    return true;
}

bool keyword(Parser *p, const char *s) {
    if (p->tok->kind != TK_ID || !equal(p->tok, s))
        return false;
    p->tok++;
    return true;
}

Token *expect(Parser *p, int kind) {
    Token *t = p->tok;
    if (!eat(p, kind)) {
        if (kind < 128)
            error_tok(t, "expected '%c', got '%s'", kind, spelling(t));
        const char *what = kind == TK_ID ? "an identifier" :
                           kind == TK_STR ? "a string literal" :
                           kind == TK_ELLIPSIS ? "'...'" : "a different token";
        error_tok(t, "expected %s, got '%s'", what, spelling(t));
    }
    return t;
}

Token *ident(Parser *p) {
    Token *t = expect(p, TK_ID);
    if (reserved(t))
        error_tok(t, "keyword '%s' cannot be used as an identifier", spelling(t));
    return t;
}

void enter_scope(Parser *p) {
    p->last_name = NULL;
    Scope *s = NEW(Scope);
    s->outer = p->scope;
    if (s->outer)
        s->space.level = s->outer->space.level + 2;
    p->scope = s;
}

void leave_scope(Parser *p) {
    p->last_name = NULL;
    p->scope = p->scope->outer;
}

Binding *lookup(Parser *p, Token *t) {
    if (p->last_name == t)
        return p->last_binding;
    p->last_name = t;
    for (Scope *s = p->scope; s; s = s->outer) {
        Binding *b = map_getn(&s->names, t->text, t->len);
        if (b)
            return p->last_binding = b;
    }
    return p->last_binding = NULL;
}

static Binding *bind_slot(Parser *p, Token *t, void **slot) {
    if (*slot)
        error_tok(t, "redeclaration of '%s' in the same scope", spelling(t));
    p->last_name = NULL;
    Binding *b = NEW(Binding);
    b->tok = t;
    *slot = b;
    return b;
}

Binding *bind_name(Parser *p, Token *t) {
    return bind_slot(p, t, map_slot(&p->scope->names, t->text, t->len));
}

Type *lookup_tag(Parser *p, Token *t, bool current_only) {
    for (Scope *s = p->scope; s; s = s->outer) {
        Type *ty = map_getn(&s->tags, t->text, t->len);
        if (ty || current_only)
            return ty;
    }
    return NULL;
}

void bind_tag(Parser *p, Token *t, Type *ty) {
    if (map_setn(&p->scope->tags, t->text, t->len, ty))
        error_tok(t, "redefinition of tag '%s'", spelling(t));
}

static Var *variable(Token *name, Type *ty) {
    Var *v = NEW(Var);
    v->ty = ty;
    v->tok = name;
    v->name = name ? spelling(name) : NULL;
    v->align = ilp32() ? preferred_align(ty) : ty->align;
    return v;
}

Var *local_var(Parser *p, Token *name, Type *ty) {
    if (!p->fn)
        error_tok(p->tok, "automatic object outside a function");
    Var *v = variable(name, ty);
    /* The i386 ABI permits a weaker alignment for bare long long and
       double on four-byte stacks. Explicit alignment is applied later. */
    if (opt.x86_bits == 16 || opt.stack4)
        v->align = ty->align;
    if (name)
        v->space = &p->scope->space;
    v->next = p->fn->locals;
    p->fn->locals = v;
    return v;
}

Var *static_var(Parser *p, Token *name, Type *ty) {
    Var *v = variable(name, ty);
    v->sym = symbol(p->obj, format(".L%d.%s", p->serial++, name ? v->name : "anon"), true);
    v->sym->kind = SYM_OBJECT;
    v->sym->readonly = object_element(ty)->is_const;
    v->sym->discardable = p->fn != NULL;
    v->sym->alignment = ty->align;
    return v;
}

Var *string_var(Parser *p, StringLit *str, Token *where) {
    Type *base = str->width == 1 ? ty_char : str->width == 2 ? ty_ushort :
                 str->is_unsigned ? ty_uint : (ilp32() ? ty_long : ty_int);
    Var *v = variable(NULL, array_of(base, str->len));
    size_t len = str->width * str->len;
    const char *bytes = (const char *)str->data;
    void **slot = map_slot(&p->strings, bytes, len);
    Symbol *s = *slot;
    if (!s) {
        s = symbol(p->obj, format(".Lstr.%d", p->serial++), true);
        s->discardable = true;
        s->alignment = 4;
        s->kind = SYM_OBJECT;
        s->sec = SEC_RODATA;
        s->value = section_alloc(p->obj, SEC_RODATA, len, 4);
        s->size = len;
        memcpy(p->obj->sec[SEC_RODATA].buf.data + s->value, bytes, len);
        *slot = s;
    }
    v->sym = s;
    v->tok = where;
    v->defined = true;
    return v;
}

static bool same_qualifiers(Type *a, Type *b) {
    return a->is_const == b->is_const && a->is_volatile == b->is_volatile &&
           a->is_restrict == b->is_restrict && a->is_atomic == b->is_atomic;
}

/* C permits a typedef to be repeated for the same type. Merely
   compatible types (notably incomplete and complete arrays) differ. */
static bool same_typedef(Type *a, Type *b) {
    while (a != b) {
        if (a->kind != b->kind || !same_qualifiers(a, b))
            return false;
        if (a->kind == TY_ARRAY && a->len != b->len)
            return false;
        if (a->kind == TY_FUNC) {
            if (a->oldstyle != b->oldstyle || a->variadic != b->variadic ||
                a->ms_abi != b->ms_abi)
                return false;
            if (ilp32() && (a->regparm != b->regparm ||
                            a->explicit_regparm != b->explicit_regparm))
                return false;
            Param *x = a->params, *y = b->params;
            while (x && y) {
                if (!same_typedef(unqualified(x->ty), unqualified(y->ty)))
                    return false;
                x = x->next;
                y = y->next;
            }
            if (x || y)
                return false;
        } else if (a->kind != TY_ARRAY && a->kind != TY_PTR) {
            return compatible(a, b);
        }
        a = a->base;
        b = b->base;
    }
    return true;
}

static void define_alias(Parser *p, Token *name, Type *ty, Attr *a) {
    if (a->has_alignas)
        error_tok(name, "alignment specified on typedef");
    if (a->align) {
        ty = copy_type(ty);
        ty->align = a->align;
        if (ilp32() && (arithmetic(ty) || ty->kind == TY_ARRAY))
            ty->explicit_align = true;
    }
    void **slot = map_slot(&p->scope->names, name->text, name->len);
    Binding *old = *slot;
    if (old && old->alias && !variably_modified(ty) && same_typedef(old->alias, ty))
        return;
    bind_slot(p, name, slot)->alias = ty;
}

/* Both declarations are visible and compatible. Preserve completed
   array extents and prototypes at every pointer/return-type layer (6.2.7).
   Do not modify types shared by previous expressions or a typedef. */
static Type *composite(Type *a, Type *b) {
    if (a == b || a->kind != b->kind)
        return b;
    if (a->kind != TY_PTR && a->kind != TY_ARRAY && a->kind != TY_FUNC)
        return b;
    Type *base = composite(a->base, b->base);
    Type *out = b;
    if (b->kind == TY_ARRAY && b->len < 0 && a->len >= 0)
        out = a;
    if (b->kind == TY_FUNC && b->oldstyle && (!a->oldstyle || !b->params))
        out = a;
    if (out->kind == TY_FUNC && !a->oldstyle && !b->oldstyle && b->params) {
        out = copy_type(out);
        Param **next = &out->params;
        for (Param *x = a->params, *y = b->params; y; x = x->next, y = y->next) {
            Param *q = NEW(Param);
            *q = *y;
            q->ty = composite(x->ty, y->ty);
            *next = q;
            next = &q->next;
        }
    }
    if (out->base != base) {
        out = copy_type(out);
        out->base = base;
        if (out->kind == TY_ARRAY && out->len >= 0 && base->size >= 0)
            out->size = out->len * base->size;
    }
    return out;
}

/* Block-scope extern declarations share an entity with file-scope ones.
   Lexical visibility is still governed solely by the active scopes. */
static Var *file_var(Parser *p, Token *name, Type *ty, Attr *a, bool definition) {
    /* Probe each table once. Neither can grow again until the declaration
       is bound. A newly inserted null slot remains invisible to lookup. */
    void **global = map_slot(&p->globals, name->text, name->len);
    void **local = map_slot(&p->scope->names, name->text, name->len);
    Var *v = *global;
    Binding *b = *local;
    if (b && (!v || !b->var || b->var->sym != v->sym))
        error_tok(name, "'%s' redeclared as a different kind of symbol", spelling(name));
    if (!v) {
        v = variable(name, ty);
        if (ilp32() && a->align)
            v->align = a->align;
        v->sym = symbol(p->obj, a->asm_name ? a->asm_name : v->name, a->is_static);
        if (!v->sym->kind)
            v->sym->kind = a->is_tls ? SYM_TLS : ty->kind == TY_FUNC ? SYM_FUNC : SYM_OBJECT;
        push(&p->file_vars, v);
        *global = v;
    } else {
        if (ilp32() && !a->align && preferred_align(ty) > v->align)
            v->align = preferred_align(ty);
        /* Empty parentheses on a definition declare exactly zero
           parameters even though the type does not include a prototype. */
        bool wrong_count = ty->kind == TY_FUNC && v->ty->kind == TY_FUNC &&
            ((definition && ty->oldstyle && !ty->params && v->ty->params) ||
             (v->defined && v->ty->oldstyle && !v->ty->params && ty->params));
        if (wrong_count || !compatible(v->ty, ty) || !same_qualifiers(v->ty, ty))
            error_tok(name, "conflicting types for '%s' ('%s' and '%s')",
                      v->name, type_name(v->ty), type_name(ty));
        if (a->is_static && !v->sym->local)
            error_tok(name, "static declaration of '%s' follows external declaration", v->name);
        if (v->sym->local && !a->is_static && !a->is_extern && ty->kind != TY_FUNC)
            error_tok(name, "non-static declaration of '%s' follows static declaration", v->name);
        if (a->asm_name && strcmp(v->sym->name, a->asm_name))
            error_tok(name, "conflicting assembler name for '%s'", v->name);
    }
    /* Thread storage belongs to the entity. Check the shared symbol even
       for extern declarations in different blocks or assembler aliases. */
    if (a->is_tls != (v->sym->kind == SYM_TLS))
        error_tok(name, "conflicting thread-local storage for '%s'", v->name);
    if (a->tls_model) {
        if (v->sym->tls_model && v->sym->tls_model != a->tls_model)
            error_tok(name, "conflicting tls_model declarations for '%s'", v->name);
        v->sym->tls_model = a->tls_model;
    }
    Binding *prev = b ? b : p->fn ? lookup(p, name) : NULL;
    if (prev && prev->var && prev->var->sym == v->sym) {
        if (!compatible(prev->var->ty, ty))
            error_tok(name, "conflicting types for '%s'", v->name);
        ty = composite(prev->var->ty, ty);
    }
    /* An extern in a block inherits information only from a declaration
       visible at this point. Do not complete an outer array by accident. */
    if (p->fn) {
        Var *block_var = variable(name, ty);
        block_var->sym = v->sym;
        v = block_var;
    }
    v->ty = ty;
    if (!b)
        b = bind_slot(p, name, local);
    b->var = v;
    if (a->align > v->align)
        v->align = a->align;
    if (a->weak)
        v->sym->weak = true;
    if (a->is_noreturn)
        v->sym->is_noreturn = true;
    /* Attributes take precedence over the active pragma. Both apply to
       extern declarations, while -fvisibility governs definitions only.
       A later declaration inherits any explicit visibility already set. */
    if (!v->sym->local && !v->sym->explicit_vis) {
        if (a->has_visibility || p->visibility.len) {
            v->sym->explicit_vis = true;
            v->sym->visibility = a->has_visibility ? a->visibility :
                p->visibility.data[p->visibility.len - 1];
        } else if (definition || a->alias || (!a->is_extern && ty->kind != TY_FUNC)) {
            v->sym->visibility = opt.visibility;
        }
    }
    if (a->section_name)
        v->sym->section_name = a->section_name;
    v->sym->alignment = v->align;
    v->sym->readonly = object_element(ty)->is_const;
    if (a->alias) {
        v->sym->alias = a->alias;
        v->sym->referenced = true;
        v->defined = true;
    }
    if (a->is_inline) v->is_inline = true;
    if (a->always_inline) v->always_inline = p->mandatory = true;
    if (a->noinline) v->noinline = true;
    if (a->gnu_inline) v->gnu_inline = true;
    if (a->indirect_branch) v->indirect_branch = a->indirect_branch;
    if (a->function_return) v->function_return = a->function_return;
    if (!p->fn && ty->kind == TY_FUNC) {
        if (v->gnu_inline && a->is_inline)
            v->external_def = !a->is_extern;
        else if (!a->is_inline || a->is_extern)
            v->external_def = true;
    }
    if (a->keep)
        v->keep = true;
    if (ty->kind != TY_FUNC && (a->asm_name || a->keep))
        v->sym->asm_referenced = true;
    return v;
}

Var *declare_extern(Parser *p, Token *name, Type *ty) {
    Attr a = {0};
    a.is_extern = true;
    return file_var(p, name, ty, &a, false);
}

static void bss(Parser *p, Var *v) {
    if (v->ty->size < 0)
        error_tok(v->tok, "storage size of '%s' is unknown", v->name);
    int align = v->align > v->ty->align ? v->align : v->ty->align;
    v->sym->sec = v->sym->kind == SYM_TLS ? SEC_TBSS : SEC_BSS;
    v->sym->size = v->ty->size;
    v->sym->alignment = align;
    v->sym->value = section_alloc(p->obj, v->sym->sec, v->sym->size, align);
    v->defined = true;
}

bool variably_modified(Type *ty) {
    for (; ty->kind == TY_PTR || ty->kind == TY_ARRAY; ty = ty->base)
        if (ty->kind == TY_ARRAY && ty->len == -2)
            return true;
    return false;
}

Node *setup_vla(Parser *p, Type *ty, Token *where) {
    if (ty->kind != TY_ARRAY && ty->kind != TY_PTR)
        return NULL;
    /* Consume the typeof operand once, before caching this declarator's size. */
    Node *before = ty->vla_setup;
    if (before) ty->vla_setup = NULL;
    Node *prefix = comma(before, setup_vla(p, ty->base, where), where);
    if (ty->kind != TY_ARRAY || !variably_sized(ty) || ty->vla_size)
        return prefix;
    Node *value = size_expr(ty, where);
    ty->vla_size = local_var(p, NULL, size_type());
    Node *lhs = ref_var(ty->vla_size, where);
    return comma(prefix, assignment(lhs, value, where, true), where);
}

static void validate_attrs(Type *ty, Attr *a, Token *name) {
    if (a->tls_model && !a->is_tls)
        error_tok(name, "tls_model requires a thread-local variable");
    if (a->is_tls && ty->kind == TY_FUNC)
        error_tok(name, "thread-local storage is invalid for a function");
    if ((a->is_inline || a->is_noreturn || a->indirect_branch || a->function_return) &&
        (ty->kind != TY_FUNC || a->is_typedef))
        error_tok(name, "function specifier on a non-function");
    if (a->has_alignas) {
        if (ty->kind == TY_FUNC || a->is_register || a->is_typedef)
            error_tok(name, "invalid use of _Alignas");
        if (a->align && a->align < ty->align)
            error_tok(name, "_Alignas cannot reduce the natural alignment");
    }
    if (ty->kind == TY_VOID && !a->is_typedef && !(a->is_extern && opt.std[0] == 'g'))
        error_tok(name, "object '%s' declared with void type", spelling(name));
}

static Node *expr_stmt(Node *expr) {
    if (!expr)
        return NULL;
    Node *n = node(N_EXPR, ty_void, expr->tok);
    n->lhs = expr;
    return n;
}

static Node *local_object(Parser *p, Token *name, Type *ty, Attr *a) {
    Node *inferred = NULL;
    if (a->cleanup && (a->is_static || a->is_extern || a->is_typedef ||
                       a->is_register || ty->kind == TY_FUNC))
        error_tok(a->cleanup, "cleanup requires an automatic object");
    if (a->infer_type) {
        if (a->is_static || a->is_extern || a->is_typedef || ty->kind == TY_FUNC)
            error_tok(name, "__auto_type requires an automatic object");
        inferred = infer_initializer(p, &ty, name);
    }
    validate_attrs(ty, a, name);
    if (a->is_tls && !a->is_static && !a->is_extern)
        error_tok(name, "block-scope thread-local object requires static or extern");
    bool vm = variably_modified(ty);
    if (a->is_typedef) {
        define_alias(p, name, ty, a);
        if (vm) mark_vla(p, NULL);
        return vm ? setup_vla(p, ty, name) : NULL;
    }
    if (a->is_extern || ty->kind == TY_FUNC) {
        if (vm)
            error_tok(name, "extern declaration has variably modified type");
        if (a->is_static || a->is_auto || a->is_register)
            error_tok(name, "invalid storage class for block-scope function");
        if (p->tok->kind == '=')
            error_tok(name, "block-scope extern cannot have an initializer");
        file_var(p, name, ty, a, false);
        return NULL;
    }
    bool vla = variably_sized(ty);
    if (vm && !vla) mark_vla(p, NULL);
    if (vla && a->is_static)
        error_tok(name, "variable length array with static storage duration");
    Node *pre = vm ? setup_vla(p, ty, name) : NULL;
    Var *v = a->is_static ? static_var(p, name, ty) : local_var(p, name, ty);
    if (a->is_tls) {
        v->sym->kind = SYM_TLS;
        v->sym->tls_model = a->tls_model;
    }
    v->is_register = a->is_register;
    if (a->is_register) v->asm_register = a->asm_name;
    if (a->align > v->align || (ilp32() && a->align))
        v->align = a->align;
    if (v->sym) {
        v->sym->section_name = a->section_name;
        v->sym->alignment = v->align;
        if (a->asm_name) {
            /* File-scope assembly can name this symbol directly. */
            v->sym->discardable = false;
        } else if (a->keep || a->section_name) {
            Node *mark = node(N_RETAIN, ty_void, name);
            mark->var = v;
            mark->next = p->retained;
            p->retained = mark;
            p->has_retained = true;
        }
        if (a->asm_name) v->sym->name = a->asm_name;
    }
    bind_name(p, name)->var = v;
    if (vla) {
        if (p->tok->kind == '=')
            error_tok(name, "variable length array cannot have an initializer");
        v->is_vla = true;
        Node *n = node(N_VLA, ty_void, name);
        n->var = v;
        n->lhs = size_expr(ty, name);
        mark_vla(p, n);
        if (a->cleanup)
            mark_cleanup(p, v, a->cleanup);
        return comma(pre, n, name);
    }
    Node *init = NULL;
    if (inferred) {
        init = assignment(ref_var(v, name), inferred, name, true);
        v->defined = true;
    } else if (eat(p, '=')) {
        init = initializer(p, v);
        v->defined = true;
    } else if (a->is_static) {
        bss(p, v);
    }
    if (v->ty->size < 0)
        error_tok(name, "incomplete type for '%s'", v->name);
    if (a->cleanup)
        mark_cleanup(p, v, a->cleanup);
    return comma(pre, init, name);
}

static bool empty_decl(Parser *p, Type *base, Attr *a, Token *start) {
    if (!eat(p, ';'))
        return false;
    if (a->is_typedef || a->is_auto || a->is_register || a->is_extern || a->is_tls ||
        a->is_static || a->is_inline || a->is_noreturn || a->has_alignas ||
        (!aggregate(base) && base->kind != TY_ENUM))
        error_tok(start, "empty declaration declares no object, tag or enumerator");
    return true;
}

Node *local_declaration(Parser *p, bool for_init) {
    Token *start = p->tok;
    Attr spec = {0};
    Type *base = specifiers(p, &spec);
    if (for_init && (spec.is_static || spec.is_extern || spec.is_typedef || spec.is_tls ||
                     p->tok->kind == ';'))
        error_tok(start, "for initializer must declare automatic or register objects");
    if (empty_decl(p, base, &spec, start))
        return NULL;
    Node *head = NULL, **tail = &head;
    size_t objects = 0;
    do {
        Attr a = spec;
        Token *name;
        Type *ty = declarator(p, base, &name, false, &a);
        if (for_init && ty->kind == TY_FUNC)
            error_tok(name, "for initializer cannot declare a function");
        Node *init = local_object(p, name, ty, &a);
        objects++;
        if (init) {
            *tail = expr_stmt(init);
            tail = &(*tail)->next;
        }
    } while (eat(p, ','));
    expect(p, ';');
    /* A for-initializer starts with an empty scope. Additional names are
       enumerators or tags, which C11 6.8.5 excludes from the declaration. */
    if (for_init && (p->scope->tags.len || p->scope->names.len != objects))
        error_tok(start, "for initializer cannot declare tags or enumerators");
    if (!head || !head->next)
        return head;
    Node *n = node(N_BLOCK, ty_void, head->tok);
    n->body = head;
    return n;
}

static void old_parameters(Parser *p, Type *ft) {
    enter_scope(p);
    while (p->tok->kind != '{') {
        Attr spec = {0};
        Type *base = specifiers(p, &spec);
        if (spec.is_static || spec.is_extern || spec.is_typedef || spec.is_auto ||
            spec.is_tls || spec.infer_type)
            error_tok(p->tok, "invalid parameter storage class");
        do {
            Attr a = spec;
            Token *name;
            Type *ty = decayed(declarator(p, base, &name, false, &a));
            Param *q = ft->params;
            while (q && !equal(name, q->var->name))
                q = q->next;
            if (!q)
                error_tok(name, "unknown parameter '%s'", spelling(name));
            bind_name(p, name)->var = q->var;
            q->var->ty = ty;
            q->var->align = ty->align;
            q->var->is_register = a.is_register;
            q->ty = ty->kind == TY_FLOAT ? ty_double : promote(ty);
        } while (eat(p, ','));
        expect(p, ';');
    }
    leave_scope(p);
}

static void register_callback(Parser *p, int sec, Symbol *func) {
    int word = ilp32() ? 4 : 8;
    size_t offset = section_alloc(p->obj, sec, word, word);
    relocate(p->obj, sec, offset, ilp32() ? REL_32 : REL_64, func, 0);
}

/* A named text section can impose extra rules on its contents. An
   ordinary out-of-line helper must not inherit those rules just because
   all calls happen to originate there. Only co-locate a private helper
   that actually references the corresponding lifetime-specific data. */
static void place_helper(Function *fn, Vec *relocs, int first) {
    char *section = fn->caller_section;
    if (!section || fn->has_asm || fn->var->sym->asm_referenced)
        return;
    const char *suffix = strrchr(section, '.');
    if (!suffix || suffix == section || strcmp(suffix, ".text"))
        return;
    size_t prefix = suffix - section;
    for (int i = first; i < relocs->len; i++) {
        Reloc *r = relocs->data[i];
        const char *name = r->sym->section_name;
        if (!name || strncmp(name, section, prefix))
            continue;
        const char *kind = name + prefix;
        if (!strcmp(kind, ".data") || !strcmp(kind, ".rodata") || !strcmp(kind, ".bss")) {
            fn->var->sym->section_name = section;
            return;
        }
    }
}

static void emit_function(Parser *p, Function *fn) {
    /* Keep an unmodified template for later always_inline calls.  The
       optimizer and register allocator mutate the function they emit. */
    if (fn->var->always_inline ||
        (opt.kernel && opt.optimize && fn->var->is_inline && fn->var->sym->local))
        fn = clone_function(fn);
    else
        fn->var->sym->aux = NULL;
    if (p->mandatory || (opt.kernel && opt.optimize))
        expand_calls(fn);
    if (opt.optimize)
        optimize_function(fn);
    Vec *relocs = &p->obj->sec[SEC_TEXT].relocs;
    int first = relocs->len;
    if (ilp32())
        codegen_i386(p->obj, fn);
    else
        codegen(p->obj, fn);
    place_helper(fn, relocs, first);
}

/* A header's unused inline functions may call APIs that are never linked.
   Start from real relocations (including function pointers and constructors).
   Each emitted function appends more text relocations. Walk those exactly once,
   so a long chain of forward references or a recursive cycle stays linear. */
static void emit_deferred(Parser *p) {
    if (!p->deferred.len)
        return;
    if (opt.optimize) {
        infer_noreturn(&p->deferred);
        constant_functions(p->obj, &p->deferred);
    }
    if (opt.optimize && opt.kernel)
        specialize_calls(p->obj, &p->deferred);
    DataTrace *data = (opt.optimize || opt.kernel || p->has_retained) ? defer_data(p->obj) : NULL;
    Vec *roots = &p->obj->retained;
    int seen = roots->len;
    Vec callbacks = {0};
    Vec *calls = &p->obj->sec[SEC_TEXT].relocs;
    int first = calls->len;
    for (int i = 0; i < p->deferred.len; i++) {
        Var *v = p->deferred.data[i];
        Symbol *s = v->sym;
        if (s->local ? s->referenced || v->keep : v->external_def)
            emit_function(p, s->aux);
        else if (!s->local && !v->always_inline)
            s->aux = NULL; /* C99 inline definition, no external definition */
    }
    bool more;
    do {
        while (first < calls->len || callbacks.len || (data && seen < roots->len)) {
            if (data && seen < roots->len) {
                data_callbacks(data, roots->data[seen++], &callbacks);
                continue;
            }
            Symbol *s;
            if (callbacks.len) {
                s = callbacks.data[--callbacks.len];
            } else {
                Reloc *r = calls->data[first++];
                s = r->sym;
            }
            if (s->local && !s->sec && s->aux)
                emit_function(p, s->aux);
            else if (data && s->discardable)
                data_callbacks(data, s, &callbacks);
        }
        /* A symbol named only by an asm operand has no binary relocation. */
        more = false;
        if (p->obj->fragments.len || ilp32()) {
            if (data)
                data_callbacks(data, NULL, &callbacks);
            for (int i = 0; i < p->deferred.len; i++) {
                Var *v = p->deferred.data[i];
                Symbol *s = v->sym;
                if (s->local && !s->sec && s->aux && s->referenced) {
                    emit_function(p, s->aux);
                    more = true;
                }
            }
        }
    } while (more || callbacks.len);
    for (int i = 0; i < p->deferred.len; i++) {
        Var *v = p->deferred.data[i];
        v->sym->aux = NULL;
    }
}

static void function_body(Parser *p, Var *v, Attr *a, Type *ft, Token *name) {
    if (v->defined)
        error_tok(name, "redefinition of '%s'", v->name);
    if (ft->base->kind != TY_VOID && ft->base->size < 0)
        error_tok(name, "function returns incomplete type");
    v->defined = true;
    v->tok = name;
    Function *fn = NEW(Function);
    fn->var = v;
    bool delay = p->mandatory || opt.kernel ||
        (v->sym->local ? (opt.optimize || v->is_inline) : !v->external_def);
    if (v->ty != ft || delay) {
        /* Parameter homes belong to the definition, which can use an
           old-style declarator even with a visible prototype. */
        fn->var = NEW(Var);
        *fn->var = *v;
        fn->var->ty = copy_type(ft);
        fn->var->ty->base = v->ty->base;
    }
    p->fn = fn;
    p->last_name = NULL;
    if (ft->param_scope)
        p->scope = ft->param_scope;
    else
        enter_scope(p);
    Node *prefix = NULL;
    for (Param *q = ft->params; q; q = q->next) {
        if (!q->name)
            error_tok(name, "missing parameter name in definition of '%s'", v->name);
        if (q->ty->size < 0)
            error_tok(q->name, "parameter has incomplete type");
        Var *param = q->var;
        param->next = fn->locals;
        fn->locals = param;
        if (q->star)
            error_tok(q->name, "unspecified array bound in function definition");
        if (!ft->param_scope)
            bind_name(p, q->name)->var = param;
        prefix = comma(prefix, q->bound, q->name);
        prefix = comma(prefix, setup_vla(p, param->ty, q->name), q->name);
    }
    fn->body = function_block(p);
    /* Keep 'used' and section metadata once per emitted function, including
       inlined copies. Anchor at entry so even an unreachable declaration in
       a live function survives, without retaining unused header functions. */
    while (p->retained) {
        Node *mark = p->retained;
        p->retained = mark->next;
        mark->next = fn->body->body;
        fn->body->body = mark;
    }
    if (prefix) {
        Node *stmt = expr_stmt(prefix);
        stmt->next = fn->body->body;
        fn->body->body = stmt;
    }
    for (int i = 0; i < fn->label_list.len; i++) {
        Label *l = fn->label_list.data[i];
        if (l->sym && l->sym->referenced)
            v->keep = true;
        if (!l->defined)
            error_tok(l->tok, "undefined label '%s'", spelling(l->tok));
    }
    leave_scope(p);
    if (a->ctor)
        register_callback(p, SEC_INIT, v->sym);
    if (a->dtor)
        register_callback(p, SEC_FINI, v->sym);
    if (!opt.syntax_only) {
        if (delay) {
            v->sym->aux = fn;
            push(&p->deferred, v);
        } else {
            emit_function(p, fn);
        }
    }
    p->fn = NULL;
}

static void external(Parser *p) {
    Token *start = p->tok;
    Attr spec = {0};
    Type *base = specifiers(p, &spec);
    if (spec.is_auto || spec.infer_type)
        error_tok(p->tok, "invalid storage class at file scope");
    if (empty_decl(p, base, &spec, start))
        return;
    bool first = true;
    do {
        Attr a = spec;
        Token *name;
        Type *ty = declarator(p, base, &name, false, &a);
        validate_attrs(ty, &a, name);
        if (a.cleanup)
            error_tok(a.cleanup, "cleanup requires an automatic object");
        if (variably_modified(ty))
            error_tok(name, "variably modified type at file scope");
        if (a.is_register) {
            if (!a.asm_name || (ty->kind != TY_PTR && !integer(ty)) ||
                ty->size != (ilp32() ? 4 : 8))
                error_tok(name, "invalid storage class at file scope");
            char *reg = a.asm_name + (a.asm_name[0] == '%');
            bool stack = !strcmp(reg, ilp32() ? "esp" : "rsp");
            if (!stack && strcmp(reg, ilp32() ? "ebp" : "rbp"))
                error_tok(name, "unsupported global register '%s'", reg);
            Var *v = variable(name, ty);
            v->is_register = true;
            v->defined = true;
            v->asm_register = reg;
            v->reg = stack ? 4 : 5; /* SP or BP */
            bind_name(p, name)->var = v;
        } else if (a.is_typedef) {
            define_alias(p, name, ty, &a);
        } else {
            if (ty->kind == TY_FUNC && ty->oldstyle && ty->params && starts_type(p, p->tok))
                old_parameters(p, ty);
            bool body = ty->kind == TY_FUNC && p->tok->kind == '{';
            Var *v = file_var(p, name, ty, &a, body || p->tok->kind == '=');
            if (body) {
                if (ty == base)
                    error_tok(name, "function definition requires a declarator");
                if (!first)
                    error_tok(name, "function definition in a list of declarators");
                function_body(p, v, &a, ty, name);
                return;
            }
            if (eat(p, '=')) {
                if (v->defined || ty->kind == TY_FUNC)
                    error_tok(name, "invalid definition of '%s'", v->name);
                v->defined = true;
                v->tentative = false;
                initializer(p, v);
            } else if (!a.is_extern && ty->kind != TY_FUNC && !v->defined) {
                v->tentative = true;
            }
        }
        first = false;
    } while (eat(p, ','));
    expect(p, ';');
}

/* Follow assembler names, including aliases of internal definitions.
   Mark the final definition live before removing unused static functions. */
static void resolve_aliases(Parser *p, bool finish) {
    for (int i = 0; i < p->file_vars.len; i++) {
        Var *v = p->file_vars.data[i];
        Symbol *s = v->sym;
        if (!s->alias)
            continue;
        Symbol *target = s;
        for (int n = 0; target && target->alias; n++) {
            if (n >= p->file_vars.len)
                error_tok(v->tok, "cyclic alias for '%s'", v->name);
            char *name = target->alias;
            target = map_get(&p->obj->globals, name);
            for (int j = 0; !target && j < p->file_vars.len; j++) {
                Var *other = p->file_vars.data[j];
                if (!strcmp(other->sym->name, name))
                    target = other->sym;
            }
            if (target)
                target->asm_referenced = target->referenced = true;
        }
        if (finish && !opt.assembly && !opt.syntax_only) {
            if (!target || !target->sec)
                error_tok(v->tok, "alias to undefined symbol '%s'", s->alias);
            s->sec = target->sec;
            s->value = target->value;
            s->size = target->size;
            s->kind = target->kind;
        }
    }
}

/* A raw assembly template can name an object directly, including one
   declared later in this translation unit. Operands rendered by the
   assembler backends separately mark their own symbols as referenced. */
static bool name_byte(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c >= 128;
}

static void keep_asm_names(Parser *p, Vec *templates) {
    for (int i = 0; i < templates->len; i++) {
        const char *s = templates->data[i];
        while (*s) {
            if (!name_byte(*s)) {
                s++;
                continue;
            }
            const char *start = s;
            while (name_byte(*s)) s++;
            Var *v = map_getn(&p->globals, start, s - start);
            if (v)
                v->sym->discardable = false;
        }
    }
}

/* A private constant callback table must not unconditionally root all
   of its functions. Let the same data trace as for local statics follow
   relocations from live code, exported tables and explicit roots. */
static void prune_tables(Parser *p) {
    if (!p->obj->sec[SEC_DATA].relocs.len && !p->obj->sec[SEC_RODATA].relocs.len)
        return;
    bool found = false;
    for (int i = 0; i < p->file_vars.len; i++) {
        Var *v = p->file_vars.data[i];
        Symbol *s = v->sym;
        if (!s->local || !s->readonly || (s->sec != SEC_DATA && s->sec != SEC_RODATA) ||
            s->alias ||
            s->weak || s->section_name || s->asm_referenced ||
            (!aggregate(v->ty) && v->ty->kind != TY_ARRAY))
            continue;
        Type *ty = object_element(v->ty);
        if (ty->is_volatile || ty->is_atomic || strchr(s->name, '$'))
            continue;
        s->discardable = true;
        found = true;
    }
    if (found) {
        keep_asm_names(p, &p->obj->file_asm);
        keep_asm_names(p, &p->asm_templates);
    }
}

void parse(Object *obj, Token *tokens) {
    Parser p = {0};
    p.tok = tokens;
    p.obj = obj;
    enter_scope(&p);
    bind_builtin_types(&p);
    while (p.tok->kind != TK_EOF) {
        if (eat(&p, ';'))
            continue;
        if (pragma_token(p.tok))
            handle_pragma(&p);
        else if (asm_keyword(p.tok))
            file_asm(&p);
        else if (equal(p.tok, "_Static_assert"))
            static_assertion(&p);
        else
            external(&p);
    }
    if (p.asm_origins.len)
        assemble_file(&p);
    resolve_aliases(&p, false);
    if (opt.optimize)
        prune_tables(&p);
    emit_deferred(&p);
    for (int i = 0; i < p.file_vars.len; i++) {
        Var *v = p.file_vars.data[i];
        if (v->tentative && !v->defined) {
            if (v->ty->kind == TY_ARRAY && v->ty->len == -1)
                v->ty = array_of(v->ty->base, 1);
            bss(&p, v);
        }
    }
    if (!opt.syntax_only && (opt.optimize || opt.kernel || p.has_retained))
        prune_data(obj);
    resolve_aliases(&p, true);
    for (int i = 0; i < p.file_vars.len; i++) {
        Var *v = p.file_vars.data[i];
        if (v->sym->local && !v->defined && v->sym->referenced)
            error_tok(v->tok, "static function '%s' used but never defined", v->name);
    }
}
