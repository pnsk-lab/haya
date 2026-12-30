#include "parse.h"

/* The low four bits are also used while parsing pointer and array qualifiers.
   Supplying a typedef where a concrete specifier was already seen starts the
   declarator, as in "typedef int T; ... unsigned T;". */
enum {
    Q_CONST = 1, Q_VOLATILE = 2, Q_RESTRICT = 4, Q_ATOMIC = 8,
    S_VOID = 16, S_BOOL, S_CHAR, S_INT, S_INT128, S_FLOAT, S_DOUBLE, S_SIGNED, S_UNSIGNED,
    S_SHORT, S_LONG, S_STRUCT, S_UNION, S_ENUM, S_TYPEOF, S_TYPEOF_UNQUAL,
    S_INFER, S_COMPLEX,
    S_TYPEDEF, S_STATIC, S_EXTERN, S_AUTO, S_REGISTER, S_TLS,
    S_INLINE, S_NORETURN, S_ALIGN, S_ATTRIBUTE, S_EXTENSION
};

/* This classifier runs even for statement-leading identifiers. Keep
   literal lengths constant so a mismatch needs no string-library calls. */
#define WORD(s) (t->len == (int)(sizeof(s) - 1) && !memcmp(t->text, s, sizeof(s) - 1))
static int spec_word(Token *t) {
    if (t->kind != TK_ID) return 0;
    switch (t->text[0]) {
    case 'a':
        if (WORD("auto")) return S_AUTO;
        break;
    case 'c':
        if (WORD("char")) return S_CHAR;
        if (WORD("const")) return Q_CONST;
        break;
    case 'd':
        if (WORD("double")) return S_DOUBLE;
        break;
    case 'e':
        if (WORD("enum")) return S_ENUM;
        if (WORD("extern")) return S_EXTERN;
        break;
    case 'f':
        if (WORD("float")) return S_FLOAT;
        break;
    case 'i':
        if (WORD("int")) return S_INT;
        if (WORD("inline")) return S_INLINE;
        break;
    case 'l':
        if (WORD("long")) return S_LONG;
        break;
    case 'r':
        if (WORD("restrict")) return Q_RESTRICT;
        if (WORD("register")) return S_REGISTER;
        break;
    case 's':
        if (WORD("struct")) return S_STRUCT;
        if (WORD("static")) return S_STATIC;
        if (WORD("short")) return S_SHORT;
        if (WORD("signed")) return S_SIGNED;
        break;
    case 't':
        if (WORD("typedef")) return S_TYPEDEF;
        if (WORD("typeof") && (!opt.std || opt.std[0] != 'c')) return S_TYPEOF;
        break;
    case 'u':
        if (WORD("unsigned")) return S_UNSIGNED;
        if (WORD("union")) return S_UNION;
        break;
    case 'v':
        if (WORD("void")) return S_VOID;
        if (WORD("volatile")) return Q_VOLATILE;
        break;
    case '_':
        if (WORD("_Bool")) return S_BOOL;
        if (WORD("_Alignas")) return S_ALIGN;
        if (WORD("_Atomic")) return Q_ATOMIC;
        if (WORD("_Noreturn")) return S_NORETURN;
        if (WORD("_Thread_local") || WORD("__thread")) return S_TLS;
        if (WORD("_Complex") || WORD("_Imaginary") || WORD("__complex__") ||
            WORD("__complex")) return S_COMPLEX;
        if (WORD("__attribute__") || WORD("__attribute")) return S_ATTRIBUTE;
        if (WORD("__extension__")) return S_EXTENSION;
        if (WORD("__typeof__") || WORD("__typeof")) return S_TYPEOF;
        if (WORD("__typeof_unqual__") || WORD("__typeof_unqual")) return S_TYPEOF_UNQUAL;
        if (WORD("__auto_type")) return S_INFER;
        if (WORD("__int128")) return S_INT128;
        if (WORD("__const__") || WORD("__const")) return Q_CONST;
        if (WORD("__volatile__") || WORD("__volatile")) return Q_VOLATILE;
        if (WORD("__restrict__") || WORD("__restrict")) return Q_RESTRICT;
        if (WORD("__inline__") || WORD("__inline")) return S_INLINE;
        if (WORD("__signed__") || WORD("__signed")) return S_SIGNED;
        break;
    }
    return 0;
}

/* Declarators, labels and member names cannot use a keyword. Reuse the
   declaration classifier before checking the remaining statement words. */
bool reserved(Token *t) {
    if (t->kind != TK_ID || t->len < 2 || t->len > 17) return false;
    if (spec_word(t)) return true;
    switch (t->text[0]) {
    case 'a': return WORD("asm") && (!opt.std || opt.std[0] != 'c');
    case 'b': return WORD("break");
    case 'c': return WORD("case") || WORD("continue");
    case 'd': return WORD("do") || WORD("default");
    case 'e': return WORD("else");
    case 'f': return WORD("for");
    case 'g': return WORD("goto");
    case 'i': return WORD("if");
    case 'r': return WORD("return");
    case 's': return WORD("sizeof") || WORD("switch");
    case 'w': return WORD("while");
    case '_':
        return WORD("_Alignof") || WORD("_Generic") || WORD("_Static_assert") ||
               WORD("__asm__") || WORD("__asm") || WORD("__alignof__") || WORD("__alignof");
    }
    return false;
}

#undef WORD

bool starts_type(Parser *p, Token *t) {
    int spec = spec_word(t);
    while (spec == S_EXTENSION) spec = spec_word(++t);
    if (spec) return true;
    if (t->kind != TK_ID) return false;
    Binding *b = lookup(p, t);
    return b && b->alias;
}

void handle_pragma(Parser *p) {
    Token *t = p->tok;
    if (eat(p, TK_VISIBILITY)) {
        if (!equal(t, "pop"))
            byte(&p->visibility, visibility_named(spelling(t)));
        else if (p->visibility.len)
            p->visibility.len--;
        else
            warn_tok(t, "#pragma GCC visibility pop without matching push");
        return;
    }
    expect(p, TK_PACK);
    int n = 0;
    for (int i = 0; i < t->len; i++) n = n * 10 + (t->text[i] - '0');
    p->pack = n;
}

static void set_alignment(Attr *a, Token *t, int64_t value) {
    if (value < 0 || value > (1 << 24) || (value & (value - 1)))
        error_tok(t, "invalid alignment, expected a power of two");
    if (a->align < value) a->align = (int)value;
}

/* GNU attributes can carry arbitrary expressions. Balance ignored argument
   lists without consuming tokens in the surrounding C declarator. */
static Token *after_arguments(Token *t) {
    if (t->kind != '(') return t;
    t++;
    int depth = 1;
    while (depth) {
        if (t->kind == TK_EOF) error_tok(t, "unterminated attribute");
        if (t->kind == '(') depth++;
        if (t->kind == ')') depth--;
        t++;
    }
    return t;
}

static Token attribute_word(Token key) {
    if (key.len >= 5 && !memcmp(key.text, "__", 2) &&
        !memcmp(key.text + key.len - 2, "__", 2)) {
        key.text += 2;
        key.len -= 4;
    }
    return key;
}

/* Section and assembler names frequently consist of adjacent literals
   produced by different macros. Keep the exact decoded spelling. */
static char *attribute_string(Parser *p, const char *what) {
    expect(p, '(');
    Token *t = p->tok;
    if (t->kind != TK_STR) error_tok(t, "expected a string literal for %s", what);
    StringLit s;
    p->tok = decode_string(t, &s);
    char *name = (char *)s.data;
    if (s.width != 1 || !*name || strlen(name) + 1 != s.len)
        error_tok(t, "invalid %s", what);
    expect(p, ')');
    return name;
}

static void set_abi(Attr *a, unsigned char abi, Token *at) {
    if (a->abi && a->abi != abi)
        error_tok(at, "conflicting calling conventions");
    a->abi = abi;
}

static void attribute_item(Parser *p, Attr *a) {
    Token key = attribute_word(*expect(p, TK_ID));
    if (equal(&key, "indirect_branch") || equal(&key, "function_return")) {
        bool indirect = equal(&key, "indirect_branch");
        char *value = attribute_string(p, spelling(&key));
        unsigned char *policy = indirect ? &a->indirect_branch : &a->function_return;
        unsigned char mode;
        if (!strcmp(value, "keep"))
            mode = THUNK_KEEP;
        else if (!strcmp(value, "thunk-extern") && !ilp32())
            mode = THUNK_EXTERN;
        else if (!strcmp(value, "thunk-inline") && indirect && opt.x86_bits != 16)
            mode = THUNK_INLINE;
        else
            error_tok(&key, "unsupported %s mode '%s'", spelling(&key), value);
        if (*policy && *policy != mode)
            error_tok(&key, "conflicting '%s' attributes", spelling(&key));
        *policy = mode;
        return;
    }
    if (equal(&key, "ms_abi") || equal(&key, "sysv_abi")) {
        int abi = equal(&key, "ms_abi") ? ABI_MS : ABI_SYSV;
        if (abi == ABI_MS && ilp32())
            error_tok(&key, "ms_abi requires x86-64");
        set_abi(a, (unsigned char)abi, &key);
        return;
    }
    if (ilp32() && equal(&key, "regparm")) {
        expect(p, '(');
        int64_t n = const_expr(p);
        expect(p, ')');
        if (n < 0 || n > 3)
            error_tok(&key, "regparm expects an integer from 0 to 3");
        if (a->regparm && a->regparm != n + 1)
            error_tok(&key, "conflicting regparm attributes");
        a->regparm = (unsigned char)(n + 1);
        return;
    }
    if (equal(&key, "aligned")) {
        int64_t n = 16;
        if (eat(p, '(') && !eat(p, ')')) {
            n = const_expr(p);
            expect(p, ')');
        }
        set_alignment(a, &key, n);
        return;
    }
    if (equal(&key, "tls_model")) {
        char *name = attribute_string(p, "tls_model");
        unsigned char model = tls_model_named(name);
        if (!model || ilp32())
            error_tok(&key, "unsupported TLS model '%s'", name);
        if (a->tls_model && a->tls_model != model)
            error_tok(&key, "conflicting tls_model attributes");
        a->tls_model = model;
        return;
    }
    if (equal(&key, "visibility")) {
        char *v = attribute_string(p, "visibility");
        a->has_visibility = true;
        a->visibility = visibility_named(v);
        if (a->visibility == VIS_INVALID)
            error_tok(&key, "unknown visibility '%s'", v);
        return;
    }
    if (equal(&key, "section") || equal(&key, "alias")) {
        bool section = equal(&key, "section");
        char **slot = section ? &a->section_name : &a->alias;
        char *value = attribute_string(p, section ? "section name" : "alias target");
        if (*slot && strcmp(*slot, value))
            error_tok(&key, "conflicting '%s' attributes", spelling(&key));
        *slot = value;
        return;
    }
    if (equal(&key, "cleanup")) {
        expect(p, '(');
        a->cleanup = ident(p);
        expect(p, ')');
        return;
    }
    if (equal(&key, "mode")) {
        expect(p, '(');
        a->mode = expect(p, TK_ID);
        expect(p, ')');
        return;
    }
    if (equal(&key, "packed")) a->packed = true;
    else if (equal(&key, "transparent_union")) a->transparent = true;
    else if (equal(&key, "weak")) a->weak = true;
    else if (equal(&key, "unused")) a->unused = true;
    else if (equal(&key, "used")) a->keep = true;
    else if (equal(&key, "noreturn")) a->noreturn_attr = true;
    else if (equal(&key, "always_inline")) a->always_inline = true;
    else if (equal(&key, "noinline")) a->noinline = true;
    else if (equal(&key, "gnu_inline")) a->gnu_inline = true;
    else if (equal(&key, "constructor")) a->ctor = true;
    else if (equal(&key, "destructor")) a->dtor = true;
    p->tok = after_arguments(p->tok);
}

void attributes(Parser *p, Attr *a) {
    if (p->tok->kind != TK_ID) return;
    if (p->tok->text[0] != '_' && p->tok->text[0] != 'a') return;
    Attr ignored = {0};
    if (!a) a = &ignored;
    while (p->tok->kind == TK_ID) {
        if (keyword(p, "__asm__") || keyword(p, "__asm") ||
            ((!opt.std || opt.std[0] != 'c') && keyword(p, "asm"))) {
            a->asm_name = attribute_string(p, "assembler name");
            continue;
        }
        if (!keyword(p, "__attribute__") && !keyword(p, "__attribute")) break;
        expect(p, '(');
        expect(p, '(');
        while (!eat(p, ')')) {
            if (eat(p, ',')) continue;
            attribute_item(p, a);
            if (!eat(p, ',')) {
                expect(p, ')');
                break;
            }
        }
        expect(p, ')');
    }
}

static unsigned qualifiers(Type *ty) {
    return (ty->is_const ? Q_CONST : 0) | (ty->is_volatile ? Q_VOLATILE : 0) |
           (ty->is_restrict ? Q_RESTRICT : 0) | (ty->is_atomic ? Q_ATOMIC : 0);
}

static Type *qualified(Type *ty, unsigned quals, Token *where) {
    if (!quals) return ty;
    if (ty->kind == TY_FUNC) error_tok(where, "cannot qualify a function type");
    Type *q = copy_type(ty);
    if (ty->kind == TY_ARRAY) {
        if (quals & Q_ATOMIC) error_tok(where, "array cannot be atomic");
        q->base = qualified(ty->base, quals, where);
        return q;
    }
    if ((quals & Q_RESTRICT) && (ty->kind != TY_PTR || ty->base->kind == TY_FUNC))
        error_tok(where, "'restrict' requires a pointer to an object");
    if ((quals & Q_ATOMIC) && (!integer(ty) && ty->kind != TY_PTR))
        error_tok(where, "atomic support requires an integer or pointer type");
    if ((quals & Q_ATOMIC) && ty->size > 8)
        error_tok(where, "atomic types wider than 64 bits are not supported");
    if (quals & Q_CONST) q->is_const = true;
    if (quals & Q_VOLATILE) q->is_volatile = true;
    if (quals & Q_RESTRICT) q->is_restrict = true;
    if (quals & Q_ATOMIC) q->is_atomic = true;
    if (ilp32() && q->is_atomic && q->size == 8 && q->align < 8)
        q->align = 8;
    return q;
}

static Type *int64_type(bool uns) {
    if (ilp32())
        return uns ? ty_ullong : ty_llong;
    return uns ? ty_ulong : ty_long;
}

/* A GNU mode selects a machine representation for the declared object,
   preserving signedness and top-level qualifiers. */
static Type *mode_type(Type *ty, Token *where) {
    Token m = attribute_word(*where);
    Type *to = NULL;
    bool word = equal(&m, "word") || equal(&m, "pointer");
    if (integer(ty) && ty->kind != TY_BOOL) {
        bool u = ty->is_unsigned;
        if (equal(&m, "QI") || equal(&m, "byte")) to = u ? ty_uchar : ty_schar;
        else if (equal(&m, "HI")) to = u ? ty_ushort : ty_short;
        else if (equal(&m, "SI")) to = u ? ty_uint : ty_int;
        else if (word) to = u ? size_type() : ptrdiff_type();
        else if (equal(&m, "DI")) to = int64_type(u);
        else if (!ilp32() && equal(&m, "TI")) to = u ? ty_u128 : ty_i128;
    } else if (floating(ty)) {
        if (equal(&m, "SF")) to = ty_float;
        else if (equal(&m, "DF")) to = ty_double;
        else if (equal(&m, "XF")) to = ty_ldouble;
    } else if (is_complex(ty)) {
        if (equal(&m, "SC")) to = ty_cfloat;
        else if (equal(&m, "DC")) to = ty_cdouble;
        else if (equal(&m, "XC")) to = ty_cldouble;
    } else if (ty->kind == TY_PTR && (word || equal(&m, ilp32() ? "SI" : "DI"))) {
        return ty;
    }
    if (!to) error_tok(where, "unsupported mode '%s' for %s", spelling(where), type_name(ty));
    return qualified(to, qualifiers(ty), where);
}

/* A transparent union is passed like its first member. Restrict this to
   matching integer-register representations. A typedef or parameter may
   opt in without changing the underlying tag or other aliases. */
static Type *transparent_union(Type *ty, Token *where) {
    if (ty->kind != TY_UNION || !ty->fields || ty->size <= 0)
        error_tok(where, "transparent_union requires a complete, nonempty union");
    for (Field *f = ty->fields; f; f = f->next) {
        if (f->bitfield || f->ty->size != ty->size || ty->size > 8 ||
            (!integer(f->ty) && f->ty->kind != TY_PTR))
            error_tok(f->name ? f->name : where,
                      "transparent_union requires equal-width integer or pointer members up to 64 bits");
    }
    if (ty->transparent) return ty;
    Type *copy = copy_type(ty);
    copy->transparent = true;
    return copy;
}

static void member_attrs(Type *record, Field *f, Attr *a, Token *at) {
    Type *ty = f->ty;
    if (a->has_alignas && a->align && a->align < ty->align)
        error_tok(at, "_Alignas cannot reduce the natural alignment");
    f->packed = a->packed;
    f->align = a->align;

    /* Unions may contain a struct with a flexible array. Track this
       transitively to check enclosing structs and arrays without a tree walk. */
    if (ty->kind == TY_ARRAY && ty->len == -1) {
        record->flexible = true;
    } else if (aggregate(ty) && ty->flexible) {
        if (record->kind == TY_STRUCT && opt.std && opt.std[0] == 'c')
            error_tok(at, "struct member contains a flexible array");
        record->flexible = true;
    }
}

static void parse_fields(Parser *p, Type *record) {
    Field **tail = &record->fields;
    while (!eat(p, '}')) {
        if (pragma_token(p->tok)) {
            handle_pragma(p);
            continue;
        }
        if (equal(p->tok, "_Static_assert")) {
            static_assertion(p);
            continue;
        }
        if (eat(p, ';')) {
            if (opt.std && opt.std[0] == 'c')
                error_tok(p->tok - 1, "extra semicolon in struct or union");
            continue;
        }
        Token *at = p->tok;
        Attr base_attr = {0};
        Type *base = specifiers(p, &base_attr);
        if (base_attr.infer_type) error_tok(at, "__auto_type cannot declare a member");
        if (base_attr.is_static || base_attr.is_extern || base_attr.is_register || base_attr.is_tls ||
            base_attr.is_auto || base_attr.is_typedef || base_attr.is_inline || base_attr.is_noreturn)
            error_tok(at, "invalid storage class or function specifier on a member");
        if (eat(p, ';')) {
            if (!aggregate(base) || base->tag)
                error_tok(at, "member declaration requires a name");
            Field *f = NEW(Field);
            f->ty = base;
            member_attrs(record, f, &base_attr, at);
            *tail = f;
            tail = &f->next;
            continue;
        }
        do {
            Attr a = base_attr;
            Field *f = NEW(Field);
            f->ty = p->tok->kind == ':' ? base : declarator(p, base, &f->name, false, &a);
            if (eat(p, ':')) {
                Token *width = p->tok;
                if (a.has_alignas) error_tok(width, "cannot specify alignment of a bit-field");
                int64_t n = const_expr(p);
                if (n < 0 || n > 64) error_tok(width, "invalid bit-field width");
                f->bitfield = true;
                f->bit_width = (int)n;
                attributes(p, &a);
            }
            member_attrs(record, f, &a, f->name ? f->name : at);
            *tail = f;
            tail = &f->next;
        } while (eat(p, ','));
        expect(p, ';');
    }
}

static Type *enum_storage(int64_t lo, uint64_t hi, bool packed, Token *t) {
    if (lo < 0) {
        if (hi > INT64_MAX) error_tok(t, "enumeration range too wide");
        if (packed && lo >= SCHAR_MIN && hi <= SCHAR_MAX) return ty_schar;
        if (packed && lo >= SHRT_MIN && hi <= SHRT_MAX) return ty_short;
        return lo >= INT_MIN && hi <= INT_MAX ? ty_int : int64_type(false);
    }
    if (packed && hi <= UCHAR_MAX) return ty_uchar;
    if (packed && hi <= USHRT_MAX) return ty_ushort;
    return hi <= UINT_MAX ? ty_uint : int64_type(true);
}

static Type *enumerators(Parser *p, Attr *attr) {
    int64_t lo = 0;
    uint64_t hi = 0;
    Vec members = {0};
    uint64_t next = 0;
    Type *next_ty = ty_int;
    bool overflow = false;
    do {
        Token *name = ident(p);
        attributes(p, NULL);
        uint64_t bits;
        Type *ty;
        if (eat(p, '=')) {
            Node *n = cond_expr(p);
            Constant c;
            if (!integer_constant(n, &c))
                error_tok(n->tok, "enumerator requires an integer constant");
            ty = n->ty;
            if (c.hi && (ty->is_unsigned || c.hi != UINT64_MAX || c.i >= 0))
                error_tok(n->tok, "enumerator value out of range");
            if (int128(ty) && !c.hi && c.i < 0) ty = int64_type(true);
            bits = (uint64_t)c.i;
        } else {
            if (overflow) error_tok(name, "enumerator value out of range");
            ty = next_ty;
            bits = next;
        }
        int64_t value = (int64_t)bits;
        if (!ty->is_unsigned && value < 0) {
            if (lo > value) lo = value;
            ty = value >= INT_MIN ? ty_int : int64_type(false);
        } else {
            if (hi < bits) hi = bits;
            if (bits <= INT_MAX) ty = ty_int;
            else if (bits <= UINT_MAX) ty = ty_uint;
            else ty = int64_type(bits > INT64_MAX);
        }
        if (ty != ty_int && opt.std && opt.std[0] == 'c')
            error_tok(name, "enumerator is outside the range of int");
        Binding *b = bind_name(p, name);
        b->is_enum = true;
        b->enum_val = value;
        b->enum_ty = ty;
        push(&members, b);
        next = bits + 1;
        overflow = ty->is_unsigned && next == 0;
        next_ty = bits == INT64_MAX ? int64_type(true) : ty;
    } while (eat(p, ',') && p->tok->kind != '}');
    expect(p, '}');
    attributes(p, attr);
    Type *base = enum_storage(lo, hi, attr->packed, p->tok - 1);
    if (attr->mode) {
        base = mode_type(base, attr->mode);
        if (int128(base)) error_tok(attr->mode, "128-bit enum types are not supported");
        if (base->size < enum_storage(lo, hi, true, attr->mode)->size)
            error_tok(attr->mode, "mode too small for enumerated values");
    }
    /* C11 enumerators have type int. For wider ranges GCC gives all
       enumerators the compatible integer type once the tag is complete. */
    if (lo < INT_MIN || hi > INT_MAX) {
        for (int i = 0; i < members.len; i++) {
            Binding *b = members.data[i];
            b->enum_ty = base;
        }
    }
    return base;
}

static Type *tag_specifier(Parser *p, TypeKind kind, Token *at) {
    Attr a = {0};
    attributes(p, &a);
    Token *tag = p->tok->kind == TK_ID ? ident(p) : NULL;
    bool definition = eat(p, '{');
    if (!tag && !definition) error_tok(p->tok, "expected a tag or '{'");
    bool local = definition || p->tok->kind == ';';
    Type *ty = tag ? lookup_tag(p, tag, local) : NULL;
    if (!ty) {
        ty = new_type(kind, -1, 1);
        ty->tag = tag;
        if (tag) bind_tag(p, tag, ty);
    } else if (ty->kind != kind) {
        error_tok(tag, "previous declaration of '%s' used a different kind of tag", spelling(tag));
    }
    if (!definition) return a.transparent ? transparent_union(ty, at) : ty;
    if (ty->size != -1) error_tok(at, "redefinition of %s", type_name(ty));
    ty->size = -2; /* detect a nested definition of the tag being completed */
    if (kind == TY_ENUM) {
        Type *underlying = enumerators(p, &a);
        ty->base = underlying;
        ty->size = underlying->size;
        ty->align = a.align > underlying->align ? a.align : underlying->align;
        ty->packed = a.packed;
        ty->is_unsigned = underlying->is_unsigned;
        complete_type(ty);
    } else {
        int pack = p->pack;
        parse_fields(p, ty);
        if (!ty->fields && opt.std && opt.std[0] == 'c')
            error_tok(at, "empty struct or union is a GNU extension");
        attributes(p, &a);
        ty->packed = a.packed;
        ty->transparent = a.transparent;
        layout_record(ty, pack, a.align, at);
    }
    return a.transparent ? transparent_union(ty, at) : ty;
}

static void alignment_specifier(Parser *p, Attr *a, Token *t) {
    a->has_alignas = true;
    expect(p, '(');
    int64_t n;
    if (starts_type(p, p->tok)) {
        Type *ty = type_name_at(p);
        if (ty->size < 0) error_tok(t, "alignment requires a complete object type");
        n = ty->align;
    } else {
        n = const_expr(p);
    }
    expect(p, ')');
    set_alignment(a, t, n);
}

static Type *type_of(Parser *p, bool unqual) {
    expect(p, '(');
    Type *ty;
    if (starts_type(p, p->tok)) {
        ty = type_name_at(p);
        if (unqual) ty = unqualified(ty);
    } else {
        Var *outer = p->fn ? p->fn->locals : NULL;
        p->unevaluated++;
        Node *arg = expression(p);
        p->unevaluated--;
        if (arg->kind == N_MEMBER && arg->field->bitfield)
            error_tok(arg->tok, "cannot apply typeof to a bit-field");
        ty = unqual ? unqualified(arg->ty) : arg->ty;
        /* Variably modified operands are evaluated. Keep the expression
           with this specifier, never with the original variable's type. */
        if (variably_modified(ty)) {
            ty = copy_type(ty);
            ty->vla_setup = arg;
        } else if (p->fn) {
            p->fn->locals = outer;
        }
    }
    expect(p, ')');
    return ty;
}

/* Unlike a normal declarator, __auto_type introduces its identifier only
   after evaluating the initializer. Its caller binds the resulting type. */
Node *infer_initializer(Parser *p, Type **ty, Token *name) {
    if (!eat(p, '=')) error_tok(name, "__auto_type requires an initializer");
    Node *value = assign_expr(p);
    if (p->tok->kind == ',') error_tok(p->tok, "__auto_type requires a single declarator");
    if (value->kind == N_MEMBER && value->field->bitfield)
        error_tok(value->tok, "__auto_type cannot infer a bit-field type");
    if (value->ty->kind == TY_VOID) error_tok(name, "__auto_type cannot infer void");
    value = decay(value);
    *ty = qualified(value->ty, qualifiers(*ty), name);
    return value;
}

/* Keep the signedness and length modifiers independent of the principal
   specifier so all permitted orderings ("int long unsigned", etc.) agree. */
static Type *read_specifiers(Parser *p, Attr *a, bool type_name) {
    Token *at = p->tok;
    Token *tls = NULL, *cx = NULL;
    int main = 0, sign = 0, length = 0, storage = 0;
    unsigned quals = 0;
    Type *ty = NULL;
    if (++p->depth > 512) error_tok(at, "type nested too deeply");

    for (;;) {
        Token *t = p->tok;
        int s = spec_word(t);
        if (!s) {
            if (t->kind != TK_ID || main || sign || length || ty || cx) break;
            Binding *b = lookup(p, t);
            if (!b || !b->alias) break;
            ty = b->alias;
            p->tok++;
            continue;
        }
        if (s == S_ATTRIBUTE) {
            attributes(p, a);
            continue;
        }
        p->tok++;
        if (s == S_EXTENSION) continue;
        if (s == S_COMPLEX) {
            if (equal(t, "_Imaginary"))
                error_tok(t, "_Imaginary types are not supported");
            if (cx || ty)
                error_tok(t, "invalid combination of complex type specifiers");
            cx = t;
            continue;
        }
        if (s >= S_TYPEDEF && s <= S_ALIGN) {
            if (type_name) error_tok(t, "unexpected '%s' in a type name", spelling(t));
            if (s == S_TLS) {
                if (tls) error_tok(t, "duplicate thread-local storage specifier");
                tls = t;
                a->is_tls = true;
            } else if (s == S_ALIGN) {
                alignment_specifier(p, a, t);
            } else if (s == S_INLINE) {
                a->is_inline = true;
            } else if (s == S_NORETURN) {
                a->is_noreturn = true;
            } else {
                if (storage) error_tok(t, "multiple storage classes in declaration");
                /* GNU __thread follows the storage class. C11 _Thread_local
                   may occur on either side of static or extern. */
                if (tls && equal(tls, "__thread"))
                    error_tok(tls, "'__thread' must follow the storage class");
                storage = s;
                if (s == S_TYPEDEF) a->is_typedef = true;
                if (s == S_STATIC) a->is_static = true;
                if (s == S_EXTERN) a->is_extern = true;
                if (s == S_AUTO) a->is_auto = true;
                if (s == S_REGISTER) a->is_register = true;
            }
            continue;
        }
        if (s <= Q_ATOMIC) {
            if (s == Q_ATOMIC && eat(p, '(')) {
                if (ty || main || sign || length) error_tok(t, "multiple types in declaration");
                ty = type_name_at(p);
                if (ty->is_const || ty->is_volatile || ty->is_atomic || ty->is_restrict)
                    error_tok(t, "_Atomic(type) requires an unqualified type");
                expect(p, ')');
            }
            quals |= (unsigned)s;
            continue;
        }
        if (ty) error_tok(t, "multiple types in declaration");
        if (s == S_INFER) {
            if (type_name) error_tok(t, "__auto_type is invalid in a type name");
            if (main || sign || length || cx) error_tok(t, "multiple types in declaration");
            a->infer_type = true;
            ty = ty_int; /* carries explicit qualifiers until infer_initializer */
        } else if (s == S_TYPEOF || s == S_TYPEOF_UNQUAL) {
            if (main || sign || length) error_tok(t, "multiple types in declaration");
            ty = type_of(p, s == S_TYPEOF_UNQUAL);
        } else if (s == S_STRUCT || s == S_UNION || s == S_ENUM) {
            if (main || sign || length) error_tok(t, "multiple types in declaration");
            ty = tag_specifier(p, s == S_STRUCT ? TY_STRUCT : s == S_UNION ? TY_UNION : TY_ENUM, t);
        } else if (s == S_SIGNED || s == S_UNSIGNED) {
            if (sign) error_tok(t, "multiple signedness specifiers");
            sign = s;
        } else if (s == S_LONG) {
            if (length < 0 || length > 1) error_tok(t, "invalid combination of type lengths");
            length++;
        } else if (s == S_SHORT) {
            if (length) error_tok(t, "invalid combination of type lengths");
            length = -1;
        } else {
            if (main) error_tok(t, "multiple types in declaration");
            main = s;
        }
    }

    if (tls && storage && storage != S_STATIC && storage != S_EXTERN)
        error_tok(tls, "thread-local storage may only combine with static or extern");
    if (cx) {
        if (ty || sign || length < 0 || length > 1 || (length && main == S_FLOAT) ||
            (main && main != S_FLOAT && main != S_DOUBLE))
            error_tok(cx, "_Complex requires a real floating type");
        if (!main && opt.std && opt.std[0] == 'c')
            error_tok(cx, "missing real type for _Complex");
        ty = main == S_FLOAT ? ty_cfloat : length ? ty_cldouble : ty_cdouble;
    }
    if (!ty) {
        bool u = sign == S_UNSIGNED;
        if (!main && !length && !sign)
            error_tok(at, "expected a type specifier");
        if (main == S_INT || !main) {
            if (length == -1) ty = u ? ty_ushort : ty_short;
            else if (length == 0) ty = u ? ty_uint : ty_int;
            else if (length == 1) ty = u ? ty_ulong : ty_long;
            else ty = u ? ty_ullong : ty_llong;
        } else if (main == S_INT128 && !length) {
            if (ilp32())
                error_tok(at, "__int128 is unavailable on i386");
            ty = u ? ty_u128 : ty_i128;
        } else if (main == S_CHAR && !length) {
            ty = u ? ty_uchar : sign ? ty_schar : ty_char;
        } else if (main == S_DOUBLE && !sign && (length == 0 || length == 1)) {
            ty = length ? ty_ldouble : ty_double;
        } else if (!sign && !length) {
            if (main == S_BOOL) ty = ty_bool;
            if (main == S_VOID) ty = ty_void;
            if (main == S_FLOAT) ty = ty_float;
        }
        if (!ty) error_tok(at, "invalid combination of type specifiers");
    }
    p->depth--;
    if (a->infer_type) {
        if (a->is_typedef || a->is_extern)
            error_tok(at, "__auto_type requires an initialized object");
        /* Validate restrict against the inferred type, not the placeholder. */
        if (quals & Q_RESTRICT) {
            ty = copy_type(ty);
            ty->is_restrict = true;
            quals &= ~Q_RESTRICT;
        }
    }
    return qualified(ty, quals, at);
}

Type *specifiers(Parser *p, Attr *attr) {
    return read_specifiers(p, attr, false);
}

/* A declarator is a path from a base type to the name. Parentheses can
   postpone a suffix until after a nested declarator. Store these steps in
   application order so no token, bound expression or tag is parsed twice. */
typedef struct Step Step;
struct Step {
    Step *next;
    Token *tok;                     /* '*', '[' or '(' */
    unsigned char quals, abi;
    bool oldstyle, variadic, minimum, star, abi_prefix;
    int64_t len;
    union {
        Node *bound;
        Scope *scope;
    };
    Param *params;
};

static Type *read_declarator(Parser *p, Type *base, Token **name, bool abstract,
                             Param *param, Attr *attr);

static void bind_parameter(Parser *p, Param *param, Type *ty, Token *name) {
    param->ty = ty;
    param->name = name;
    if (name) {
        Var *v = NEW(Var);
        v->name = spelling(name);
        v->tok = name;
        v->ty = ty;
        v->align = ty->align;
        v->is_param = true;
        param->var = v;
        bind_name(p, name)->var = v;
    }
}

static void parameters(Parser *p, Step *step) {
    if (eat(p, ')')) {
        step->oldstyle = true;
        return;
    }
    Param **tail = &step->params;
    enter_scope(p);
    step->scope = p->scope;
    if (p->tok->kind == TK_ID && !starts_type(p, p->tok)) {
        /* Old-style definition. The declarations following the closing
           parenthesis replace the default int parameter types. */
        step->oldstyle = true;
        do {
            *tail = NEW(Param);
            bind_parameter(p, *tail, ty_int, ident(p));
            tail = &(*tail)->next;
        } while (eat(p, ','));
    } else {
        do {
            if (eat(p, TK_ELLIPSIS)) {
                if (!step->params) error_tok(p->tok - 1, "expected a parameter before '...'");
                step->variadic = true;
                break;
            }
            Token *t = p->tok;
            Attr a = {0};
            Type *base = specifiers(p, &a);
            if (a.infer_type) error_tok(t, "__auto_type cannot declare a parameter");
            if (a.is_tls || a.is_auto || a.is_static || a.is_extern || a.is_typedef || a.is_inline ||
                a.is_noreturn || a.has_alignas)
                error_tok(t, "invalid specifier for function parameter");
            Token *name = NULL;
            Param *param = NEW(Param);
            Type *ty = read_declarator(p, base, &name, true, param, &a);
            if (ty->kind == TY_VOID) {
                if (step->params || name || p->tok->kind != ')' || ty->is_const || ty->is_volatile)
                    error_tok(t, "'void' must be the only parameter");
                break;
            }
            if (ty->kind == TY_ARRAY && !ty->vla_size)
                param->bound = comma(ty->vla_setup, ty->vla_len, t);
            if (ty->kind == TY_FUNC || ty->kind == TY_ARRAY) ty = decayed(ty);
            bind_parameter(p, param, ty, name);
            if (param->var) param->var->is_register = a.is_register;
            *tail = param;
            tail = &(*tail)->next;
        } while (eat(p, ','));
    }
    expect(p, ')');
    leave_scope(p);
}

static void array_bound(Parser *p, Step *step) {
    for (;;) {
        int q = spec_word(p->tok);
        if (q && q <= Q_ATOMIC) {
            step->quals |= (unsigned)q;
            p->tok++;
        } else if (q == S_STATIC && !step->minimum) {
            step->minimum = true;
            p->tok++;
        } else break;
    }
    if (eat(p, ']')) {
        if (step->minimum) error_tok(step->tok, "expected a bound after 'static'");
        step->len = -1;
        return;
    }
    if (p->tok->kind == '*' && p->tok[1].kind == ']') {
        if (step->minimum) error_tok(step->tok, "invalid '*' after 'static'");
        p->tok += 2;
        step->star = true;
        step->len = -2;
        return;
    }
    Node *expr = assign_expr(p);
    if (!integer(expr->ty)) error_tok(expr->tok, "array bound must have integer type");
    Constant c;
    if (integer_constant(expr, &c)) {
        if (c.hi || c.i < 0) error_tok(expr->tok, "negative or excessive array bound");
        if (!c.i && opt.std && opt.std[0] == 'c')
            error_tok(expr->tok, "zero-length array is a GNU extension");
        step->len = c.i;
    } else {
        step->len = -2;
        step->bound = expr;
    }
    expect(p, ']');
}

/* Attributes may start either a parameter list or a grouped declarator
   such as (__attribute__((ms_abi)) *callback). Look past them without
   evaluating their operands or consuming the opening parenthesis. */
static bool parameter_list(Parser *p, Token *t) {
    while (spec_word(t) == S_ATTRIBUTE)
        t = after_arguments(t + 1);
    return t->kind == ')' || starts_type(p, t);
}

static Step *path(Parser *p, Token **name, bool abstract, Attr *a) {
    if (++p->depth > 512) error_tok(p->tok, "declarator nested too deeply");
    Step *first = NULL;
    Step **tail = &first;
    /* A specifier outside parentheses belongs to the declaration. Inside
       (MS *factory(void))(int), MS belongs to the returned callback. */
    unsigned char outer_abi = a->abi;
    a->abi = ABI_DEFAULT;
    attributes(p, a);
    while (eat(p, '*')) {
        Step *ptr = NEW(Step);
        ptr->tok = p->tok - 1;
        ptr->abi_prefix = a->abi != ABI_DEFAULT;
        for (;;) {
            int q = spec_word(p->tok);
            if (q && q <= Q_ATOMIC) {
                ptr->quals |= (unsigned)q;
                p->tok++;
            } else if (q == S_ATTRIBUTE) {
                attributes(p, a);
            } else break;
        }
        ptr->abi = a->abi;
        a->abi = ABI_DEFAULT;
        *tail = ptr;
        tail = &ptr->next;
    }

    Step *nested = NULL;
    if (p->tok->kind == '(' && !(abstract && parameter_list(p, p->tok + 1))) {
        p->tok++;
        nested = path(p, name, abstract, a);
        expect(p, ')');
    } else if (!abstract || p->tok->kind == TK_ID) {
        *name = ident(p);
    }

    while (p->tok->kind == '(' || p->tok->kind == '[') {
        Step *outer = NEW(Step);
        outer->tok = p->tok++;
        if (outer->tok->kind == '(') parameters(p, outer);
        else array_bound(p, outer);
        outer->next = nested;
        nested = outer;
    }
    *tail = nested;
    attributes(p, a);
    if (outer_abi)
        set_abi(a, outer_abi, p->tok);
    p->depth--;
    return first;
}

/* In "typeof(*p++) a, b" GNU C evaluates p++ for each declarator.
   Dimensions introduced by casts within the operand, on the other hand,
   already have their values saved by the first declarator. Replace only
   assignments to those hidden size variables with reads of the same value. */
static Node *repeat_operand(Node *n, Type *ty) {
    if (!n) return NULL;
    if (n->kind == N_ASSIGN && n->lhs->kind == N_VAR) {
        for (Type *t = ty; t->kind == TY_PTR || t->kind == TY_ARRAY; t = t->base)
            if (t->vla_size == n->lhs->var) return n->lhs;
    }
    Node *lhs = repeat_operand(n->lhs, ty);
    Node *rhs = repeat_operand(n->rhs, ty);
    if (lhs == n->lhs && rhs == n->rhs) return n;
    Node *copy = NEW(Node);
    *copy = *n;
    copy->lhs = lhs;
    copy->rhs = rhs;
    return copy;
}

/* Clone to the first function in the declarator. A function-pointer typedef
   can be reused with a different ABI without mutating the original. */
static Type *apply_abi(Type *ty, int regparm, unsigned char abi, Token *where) {
    Type *result = copy_type(ty);
    Type *out = result;
    while (out->kind == TY_PTR || out->kind == TY_ARRAY) {
        out->base = copy_type(out->base);
        out = out->base;
    }
    if (out->kind != TY_FUNC)
        error_tok(where, "%s requires a function type", regparm ? "regparm" : "calling convention");
    if (regparm) {
        out->regparm = regparm - 1;
        out->explicit_regparm = true;
    }
    if (abi) {
        if (out->explicit_abi && out->ms_abi != (abi == ABI_MS))
            error_tok(where, "conflicting calling conventions");
        out->ms_abi = abi == ABI_MS;
        out->explicit_abi = true;
    }
    return result;
}

static Type *read_declarator(Parser *p, Type *base, Token **name, bool abstract,
                             Param *param, Attr *attr) {
    *name = NULL;
    Type *ty = base;
    Step *steps = path(p, name, abstract, attr);
    if (attr && attr->infer_type) {
        if (steps) error_tok(steps->tok, "__auto_type requires a plain identifier");
        if (attr->mode) error_tok(attr->mode, "mode on __auto_type is not supported");
    }
    if ((base->kind == TY_PTR || base->kind == TY_ARRAY) && base->vla_setup &&
        attr && !param && (p->tok->kind == ',' || p->tok->kind == '=')) {
        ty = copy_type(base);
        base->vla_setup = repeat_operand(base->vla_setup, base);
    }
    for (Step *s = steps; s; s = s->next) {
        Token *t = s->tok;
        if (t->kind == '*') {
            if (s->abi) {
                Type *fn = ty;
                while (fn->kind == TY_PTR || fn->kind == TY_ARRAY)
                    fn = fn->base;
                if (fn->kind == TY_FUNC)
                    ty = apply_abi(ty, 0, s->abi, t);
                else if (s->abi_prefix)
                    error_tok(t, "calling convention requires a function type");
                else
                    set_abi(attr, s->abi, t);
            }
            ty = qualified(pointer_to(ty), s->quals, t);
        } else if (t->kind == '(') {
            if (ty->kind == TY_ARRAY || ty->kind == TY_FUNC)
                error_tok(t, "a function cannot return an array or function");
            if (s->oldstyle && s->params &&
                (s->next || (p->tok->kind != '{' && !starts_type(p, p->tok))))
                error_tok(t, "an identifier list requires a function definition");
            ty = function_of(ty);
            ty->params = s->params;
            ty->param_scope = s->scope;
            ty->oldstyle = s->oldstyle;
            ty->variadic = s->variadic;
        } else {
            if (ty->size < 0 || ty->kind == TY_VOID || ty->kind == TY_FUNC)
                error_tok(t, "array element type must be a complete object type");
            if (aggregate(ty) && ty->flexible && opt.std && opt.std[0] == 'c')
                error_tok(t, "array element type contains a flexible array");
            if ((s->quals || s->minimum) && (!param || s->next))
                error_tok(t, "qualifiers or 'static' require an outermost array parameter");
            if (s->star) {
                if (!param) error_tok(t, "'[*]' is only allowed in prototypes");
                param->star = true;
            }
            if (ty->size && s->len > (ilp32() ? INT32_MAX : INT64_MAX) / ty->size)
                error_tok(t, "array size exceeds implementation limit");
            if (param && !s->next) {
                param->bound = s->bound;
                ty = qualified(pointer_to(ty), s->quals, t);
            } else {
                ty = array_of(ty, s->len);
                ty->vla_len = s->bound;
            }
        }
    }
    if (attr && attr->mode) ty = mode_type(ty, attr->mode);
    if (attr && (attr->regparm || attr->abi))
        ty = apply_abi(ty, attr->regparm, attr->abi, *name ? *name : p->tok);
    /* _Noreturn is a C function specifier. The GNU spelling also appears
       on callback members and typedefs, where it is an optimization hint. */
    if (attr && attr->noreturn_attr) {
        Type *fn = ty;
        while (fn->kind == TY_PTR || fn->kind == TY_ARRAY)
            fn = fn->base;
        if (fn->kind != TY_FUNC)
            error_tok(*name ? *name : p->tok, "noreturn requires a function type");
        if (fn == ty && !attr->is_typedef && !param)
            attr->is_noreturn = true;
    }
    if (attr && attr->transparent)
        ty = transparent_union(ty, *name ? *name : p->tok);
    return ty;
}

Type *declarator(Parser *p, Type *base, Token **name, bool abstract, Attr *attr) {
    return read_declarator(p, base, name, abstract, NULL, attr);
}

Type *type_name_at(Parser *p) {
    Attr a = {0};
    Type *base = read_specifiers(p, &a, true);
    Token *name = NULL;
    Type *ty = declarator(p, base, &name, true, &a);
    if (name) error_tok(name, "unexpected identifier in type name");
    return ty;
}
