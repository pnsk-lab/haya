#include "parse.h"

/* A brace pair establishes a current object. Keep the path to each explicitly
   mentioned subobject, so a designator can move backwards and the following
   undesignated initializer can continue at exactly the right depth. This
   avoids reparsing expressions to infer array bounds, and uses no slots for
   the holes in a sparse array. */
typedef struct Part Part;
typedef struct {
    Part *head, *tail;
    Map index;
    int extent, depth;
} Children;

struct Part {
    Part *parent, *next;
    Field *field;             /* NULL for array elements */
    int64_t key;              /* field identity or element number */
    int64_t offset;           /* absolute within the initialized object */
    Type *ty;
    Token *tok;               /* NULL while only a path to a designator */
    Node *expr;
    StringLit *str;
    Children *children;
};

typedef struct Fill Fill;
struct Fill {
    Fill *next;
    Token *tok;
    size_t offset, count;
    unsigned char pattern[32]; /* largest scalar is a pair of x87 values */
};

typedef struct {
    Parser *p;
    Var *var;
    Node *head, *tail;
    Map repeated;             /* nonconstant expressions in GNU ranges */
    Fill *fills;              /* long constant ranges in a flat array */
} Init;

typedef struct Range Range;
struct Range {
    Part *lo;
    int64_t hi;
    Range *next;
};

typedef struct {
    Node *expr;
    Var *saved;
} Repeated;

static bool composite(Type *ty) {
    return ty->kind == TY_ARRAY || aggregate(ty);
}

static bool extensions(void) {
    return !opt.std || !strncmp(opt.std, "gnu", 3);
}

/* GNU literal copies ignore the object's cv-qualifiers. For an array those
   qualifiers reside on the element type, below all array dimensions. */
static bool literal_compatible(Type *a, Type *b) {
    if (extensions()) {
        while (a->kind == TY_ARRAY && b->kind == TY_ARRAY) {
            if (a->len >= 0 && b->len >= 0 && a->len != b->len)
                return false;
            a = a->base;
            b = b->base;
        }
    }
    return compatible(a, b);
}

static Node *literal_source(Node *e) {
    while (e->kind == N_CAST && compatible(e->ty, e->lhs->ty))
        e = e->lhs;
    return e;
}

static Field *named_field(Field *f) {
    /* Unnamed bit-fields are padding. Anonymous unions and structures,
       on the other hand, participate in positional initialization. */
    while (f && !f->name && f->bitfield)
        f = f->next;
    return f;
}

static void index_part(Children *c, Part *part) {
    map_setn(&c->index, (const char *)&part->key, sizeof(part->key), part);
}

static void check_index(Type *array, int64_t i, Token *where) {
    if (i < 0 || (array->len >= 0 && i >= array->len))
        error_tok(where, "array designator is outside the array bounds");
    int64_t stride = array->base->size;
    if (i >= INT32_MAX || (stride && i >= INT32_MAX / stride))
        error_tok(where, "initialized array exceeds the target size limit");
}

static Part *child(Part *parent, Field *field, int64_t i, Token *where) {
    Type *container = parent->ty;
    int64_t key = field ? (int64_t)(uintptr_t)field : i;
    Type *ty = field ? field->ty : container->base;
    if (ty->size < 0 && !(extensions() && field && !parent->parent &&
                          ty->kind == TY_ARRAY && ty->len == -1))
        error_tok(where, "cannot initialize a flexible array member");
    if (!field)
        check_index(container, i, where);

    Children *c = parent->children;
    if (!c || (container->kind == TY_UNION && c->head && c->head->field != field)) {
        parent->children = c = NEW(Children);
        /* Elided braces and designators can nest more deeply than tokens
           alone suggest. Bound the depth of the later recursive walks. */
        c->depth = parent->parent ? parent->parent->children->depth + 1 : 1;
        if (c->depth > 512)
            error_tok(where, "initializer nesting is too deep");
    }

    /* Only build an index if the initializer is out of order. */
    if (!c->index.len && c->tail &&
        (field ? field != c->tail->field->next : i < c->extent))
        for (Part *a = c->head; a; a = a->next)
            index_part(c, a);
    if (c->index.len) {
        Part *old = map_getn(&c->index, (const char *)&key, sizeof(key));
        if (old)
            return old;
    }

    Part *a = NEW(Part);
    a->parent = parent;
    a->field = field;
    a->key = key;
    a->ty = ty;
    a->offset = parent->offset + (field ? field->offset : i * ty->size);
    if (c->tail)
        c->tail->next = a;
    else
        c->head = a;
    c->tail = a;
    if (c->index.len)
        index_part(c, a);
    if (!field && i >= c->extent)
        c->extent = (int)(i + 1);
    return a;
}

static Part *first(Part *a, Token *where) {
    if (a->ty->kind == TY_ARRAY) {
        if (!a->ty->len)
            error_tok(where, "excess element in empty array initializer");
        return child(a, NULL, 0, where);
    }
    Field *f = named_field(a->ty->fields);
    if (!f)
        error_tok(where, "excess element in empty record initializer");
    return child(a, f, 0, where);
}

/* Resume after the last initialized subobject, climbing through elided
   braces until there is a following sibling or we reach the brace pair. */
static Part *following(Part *root, Part *a, Token *where) {
    for (; a != root; a = a->parent) {
        Part *outer = a->parent;
        if (outer->ty->kind == TY_ARRAY) {
            int64_t i = a->key + 1;
            if (outer->ty->len < 0 || i < outer->ty->len)
                return child(outer, NULL, i, where);
        } else if (outer->ty->kind == TY_STRUCT) {
            Field *f = named_field(a->field->next);
            if (f)
                return child(outer, f, 0, where);
        }
    }
    error_tok(where, "excess element in initializer");
}

static Part *designated_field(Part *a, Token *name) {
    if (!aggregate(a->ty))
        error_tok(name, "field designator requires a struct or union");
    for (Field *f = a->ty->fields; f; f = f->next) {
        if (f->name) {
            if (name->len == f->name->len && !memcmp(name->text, f->name->text, name->len))
                return child(a, f, 0, name);
        } else if (aggregate(f->ty) && find_field(f->ty, name)) {
            /* Keep the anonymous member in the path for union reselection. */
            return designated_field(child(a, f, 0, name), name);
        }
    }
    error_tok(name, "no member named '%s' in '%s'", spelling(name), type_name(a->ty));
}

static Part *designation(Parser *p, Part *a, Range **ranges) {
    for (;;) {
        Token *t = p->tok;
        if (eat(p, '[')) {
            if (a->ty->kind != TY_ARRAY)
                error_tok(t, "array designator requires an array");
            int64_t i = const_expr(p);
            a = child(a, NULL, i, t);
            if (extensions() && eat(p, TK_ELLIPSIS)) {
                int64_t hi = const_expr(p);
                if (hi < i)
                    error_tok(t, "empty array designator range");
                check_index(a->parent->ty, hi, t);
                if (hi > i) {
                    Range *r = NEW(Range);
                    r->lo = a;
                    r->hi = hi;
                    r->next = *ranges;
                    *ranges = r;
                }
            }
            expect(p, ']');
        } else if (eat(p, '.')) {
            a = designated_field(a, ident(p));
        } else {
            expect(p, '=');
            return a;
        }
    }
}

static void replace(Part *a, Token *where) {
    a->tok = where;
    a->expr = NULL;
    a->str = NULL;
    a->children = NULL;
}

/* Parse a range initializer only once. Copies share expression nodes.
   Nonconstant ones are saved into a temporary at their first surviving use,
   even if a later designator overwrote the first element of the range. */
static void mark_repeated(Init *l, Part *a) {
    if (a->expr && !evaluate(a->expr, NULL)) {
        Repeated *r = NEW(Repeated);
        r->expr = a->expr;
        map_setn(&l->repeated, (const char *)&r->expr, sizeof(r->expr), r);
    }
    if (a->children)
        for (Part *c = a->children->head; c; c = c->next)
            mark_repeated(l, c);
}

static void duplicate(Part *dst, Part *src) {
    replace(dst, src->tok);
    dst->expr = src->expr;
    dst->str = src->str;
    if (src->children)
        for (Part *c = src->children->head; c; c = c->next)
            duplicate(child(dst, c->field, c->key, c->tok), c);
}

static Part *spread(Part *base, Range *path) {
    Part *a = path->lo;
    Part *last = NULL;
    int64_t start = a->field ? 0 : a->key;
    for (int64_t i = start; i <= path->hi; i++) {
        last = base == a->parent && i == start ? a : child(base, a->field, i, a->tok);
        if (path->next)
            last = spread(last, path->next);
        else if (last != a)
            duplicate(last, a);
    }
    return last;
}

/* Fill in the fixed steps between ranges, e.g. [1 ... 3].m[4 ... 5].x. */
static Part *range_path(Part *a, Range *ranges, Range *tail) {
    Range step = { a, a->field ? 0 : a->key, tail };
    if (a == ranges->lo) {
        step.hi = ranges->hi;
        ranges = ranges->next;
    }
    if (ranges)
        return range_path(a->parent, ranges, &step);
    return spread(a->parent, &step);
}

static bool character_array(Type *ty) {
    if (ty->kind != TY_ARRAY)
        return false;
    TypeKind k = ty->base->kind;
    return k == TY_CHAR || k == TY_SCHAR || k == TY_UCHAR ||
           k == TY_USHORT || k == TY_INT || k == TY_UINT;
}

/* A string followed by [i], + n, etc. starts an ordinary expression. Look
   past adjacent tokens before deciding to take the string shortcut. */
static Part *string_init(Parser *p, Part *a, bool elide) {
    Token *start = p->tok;
    int parens = 0;
    while (start->kind == '(') {
        parens++;
        start++;
    }
    if (start->kind != TK_STR)
        return NULL;
    Token *end = start;
    while (end->kind == TK_STR)
        end++;
    for (int i = 0; i < parens; i++)
        if ((end++)->kind != ')')
            return NULL;
    if (end->kind != ',' && end->kind != ';' && end->kind != '}')
        return NULL;

    Type *ty = a->ty;
    while (!character_array(ty)) {
        if (!elide || !composite(ty))
            return NULL;
        if (ty->kind == TY_ARRAY) {
            ty = ty->base;
        } else {
            Field *f = named_field(ty->fields);
            if (!f)
                return NULL;
            ty = f->ty;
        }
    }
    while (a->ty != ty)
        a = first(a, start);

    StringLit *s = NEW(StringLit);
    decode_string(start, s);
    if (s->width != ty->base->size || (s->width > 1 && s->is_unsigned != ty->base->is_unsigned))
        error_tok(start, "incompatible string literal for '%s'", type_name(ty));
    if (ty->len >= 0 && (size_t)ty->len < s->len - 1)
        warn_tok(start, "initializer string is too long for '%s'", type_name(ty));
    replace(a, start);
    a->str = s;
    p->tok = end;
    return a;
}

static Part *value(Init *l, Part *a, bool elide);
static bool trivial_zero(Part *a);
static void write_number(unsigned char *dst, Part *a, Constant *v);

/* A long, previously untouched range only needs its endpoints in the
   cursor tree. Save the interior as one pattern, which is applied before
   the explicit elements so any later designators can still override it. */
static bool compact_range(Init *l, Range *r, Part *a) {
    if (r->next || a != r->lo || a->parent->parent ||
        a->parent->children->extent != a->key + 1)
        return false;
    if (trivial_zero(a))
        return true;
    if (r->hi - a->key < 64 || !scalar(a->ty) || a->ty->is_volatile || a->ty->is_atomic)
        return false;
    Constant v;
    if (!a->expr || !evaluate(a->expr, &v) || v.sym)
        return false;
    Fill *f = NEW(Fill);
    f->tok = a->tok;
    f->offset = a->offset + a->ty->size;
    f->count = r->hi - a->key - 1;
    write_number(f->pattern, a, &v);
    f->next = l->fills;
    l->fills = f;
    return true;
}

static void list(Init *l, Part *root) {
    Parser *p = l->p;
    if (eat(p, '}')) {
        if (scalar(root->ty))
            root->expr = convert_assign(root->ty, num(0, ty_int, root->tok), root->tok);
        return;
    }
    if (!composite(root->ty) || string_init(p, root, false)) {
        if (!composite(root->ty))
            value(l, root, false);
        eat(p, ',');
        expect(p, '}');
        return;
    }
    Part *last = NULL;
    for (;;) {
        Part *a;
        Range *ranges = NULL;
        if (p->tok->kind == '[' || p->tok->kind == '.')
            a = designation(p, root, &ranges);
        else
            a = last ? following(root, last, p->tok) : first(root, p->tok);
        last = value(l, a, true);
        if (ranges) {
            if (compact_range(l, ranges, last)) {
                last = child(last->parent, NULL, ranges->hi, last->tok);
                replace(last, a->tok);
                last->expr = a->expr;
            } else {
                if (!l->var->sym)
                    mark_repeated(l, last);
                last = range_path(last, ranges, NULL);
            }
        }
        if (eat(p, '}'))
            return;
        expect(p, ',');
        if (eat(p, '}'))
            return;
    }
}

static Part *value(Init *l, Part *a, bool elide) {
    Parser *p = l->p;
    Token *where = p->tok;
    if (eat(p, '{')) {
        if (++p->depth > 512)
            error_tok(where, "initializer nesting is too deep");
        replace(a, where);
        list(l, a);
        p->depth--;
        return a;
    }
    if (composite(a->ty)) {
        Part *str = string_init(p, a, elide);
        if (str)
            return str;
    }
    Node *expr = assign_expr(p);
    while (composite(a->ty)) {
        if (aggregate(a->ty) && compatible(a->ty, expr->ty))
            break;
        if (a->ty->kind == TY_ARRAY && expr->kind == N_COMPOUND &&
            (!expr->lhs || (l->var->sym && extensions())) && literal_compatible(a->ty, expr->ty))
            break;
        if (!elide)
            error_tok(where, "invalid initializer for '%s'", type_name(a->ty));
        a = first(a, where);
    }
    replace(a, where);
    a->expr = a->ty->kind == TY_ARRAY ? expr : convert_assign(a->ty, expr, where);
    return a;
}

static size_t string_bytes(Part *a) {
    size_t n = a->str->len * a->str->width;
    return n < (size_t)a->ty->size ? n : (size_t)a->ty->size;
}

static void write_bits(unsigned char *dst, Field *field, uint64_t bits) {
    /* A packed 64-bit field can span nine bytes. Don't shift by the full
       width, or load/store outside the initialized object. */
    int shift = field->bit_offset;
    int remaining = field->bit_width;
    while (remaining) {
        int n = remaining < 8 - shift ? remaining : 8 - shift;
        unsigned mask = (1u << n) - 1;
        *dst = (*dst & ~(mask << shift)) | ((bits & mask) << shift);
        dst++;
        bits >>= n;
        remaining -= n;
        shift = 0;
    }
}

static void write_real(unsigned char *dst, Type *ty, long double *value) {
    if (ty->kind == TY_FLOAT) {
        float f = (float)*value;
        memcpy(dst, &f, sizeof(f));
    } else if (ty->kind == TY_DOUBLE) {
        double d = (double)*value;
        memcpy(dst, &d, sizeof(d));
    } else {
        memcpy(dst, value, 10); /* x87 value, leave the target padding zero */
    }
}

static void write_number(unsigned char *dst, Part *a, Constant *v) {
    if (a->field && a->field->bitfield) {
        write_bits(dst, a->field, v->i);
    } else if (int128(a->ty)) {
        memcpy(dst, &v->i, 8);
        memcpy(dst + 8, &v->hi, 8);
    } else if (is_complex(a->ty)) {
        /* C complex objects have the representation of a two-element
           array. Include any per-component padding in the stride. */
        Type *base = a->ty->base;
        write_real(dst, base, &v->f);
        write_real(dst + base->size, base, &v->im);
    } else if (floating(a->ty)) {
        write_real(dst, a->ty, &v->f);
    } else {
        memcpy(dst, &v->i, a->ty->size);
    }
}

/* File-scope compound literal as a value (a common extension). Copy the
   relocations too, rebasing the destination fields, not the addends. */
static void copy_literal(Object *obj, Symbol *dst, Part *a, Symbol *src) {
    size_t off = dst->value + a->offset;
    if (src->size != (size_t)a->ty->size)
        error_tok(a->tok, "mismatched sizes in compound literal initializer");
    Section *s = &obj->sec[src->sec];
    unsigned char *out = obj->sec[dst->sec].buf.data + off;
    bool bitfield = a->field && a->field->bitfield;
    if (bitfield) {
        uint64_t bits = 0;
        if (!nobits(src->sec))
            memcpy(&bits, s->buf.data + src->value, src->size < 8 ? src->size : 8);
        write_bits(out, a->field, bits);
    } else if (!nobits(src->sec)) {
        memcpy(out, s->buf.data + src->value, src->size);
    }
    int end = s->relocs.len;
    for (int i = 0; i < end; i++) {
        Reloc *r = s->relocs.data[i];
        if (r->offset >= src->value && r->offset - src->value < src->size) {
            if (bitfield)
                error_tok(a->tok, "cannot represent an address in this initializer");
            relocate(obj, dst->sec, off + (r->offset - src->value), r->type, r->sym, r->addend);
        }
    }
}

/* A subobject may be designated after its containing object was initialized
   with a compound literal. Remove any inherited relocations in that range,
   otherwise even an explicit null pointer could be patched by the linker. */
static void forget_relocs(Vec *relocs, int first, size_t off, size_t len) {
    int j = first;
    for (int i = first; i < relocs->len; i++) {
        Reloc *r = relocs->data[i];
        if (r->offset - off >= len)
            relocs->data[j++] = r;
    }
    relocs->len = j;
}

static void emit_constant(Object *obj, Symbol *sym, Part *a) {
    Constant v;
    if (!scalar(a->ty) || !evaluate(a->expr, &v))
        error_tok(a->tok, "initializer is not a compile-time constant");
    size_t off = sym->value + a->offset;
    if (v.sym) {
        if ((a->field && a->field->bitfield) || a->ty->size != (ilp32() ? 4 : 8))
            error_tok(a->tok, "cannot represent an address in this initializer");
        relocate(obj, sym->sec, off, ilp32() ? REL_32 : REL_64, v.sym, v.i);
    } else {
        write_number(obj->sec[sym->sec].buf.data + off, a, &v);
    }
}

/* GNU C allows a block-scope compound literal to supply the value of a
   like-typed static object. Reuse the typed, flattened stores generated by
   emit_local, without giving the literal itself static storage duration.
   In particular, &((T){...}) still denotes an automatic object. */
static void literal_store(Object *obj, Symbol *sym, Part *a, Var *literal, Node *op) {
    if (op->kind != N_ZERO && op->kind != N_ASSIGN && op->kind != N_COPY)
        error_tok(op->tok, "initializer is not a compile-time constant");
    Part sub = { .tok = op->tok, .offset = a->offset, .field = a->field, .ty = op->lhs->ty };
    Node *base = op->lhs;
    if (base->kind == N_MEMBER) {
        sub.field = base->field;
        sub.offset += sub.field->offset;
        base = base->lhs;
    }
    if (base->kind != N_VAR || base->var != literal)
        error_tok(op->tok, "initializer is not a compile-time constant");
    if (op->kind == N_ZERO)
        return; /* Static storage was already cleared. */
    if (op->kind == N_COPY) {
        Symbol *src = op->rhs->kind == N_VAR ? op->rhs->var->sym : NULL;
        if (!src || src->sec != SEC_RODATA || op->bytes > src->size)
            error_tok(op->tok, "initializer is not a compile-time constant");
        memcpy(obj->sec[sym->sec].buf.data + sym->value + sub.offset,
               obj->sec[src->sec].buf.data + src->value, op->bytes);
        return;
    }
    sub.expr = op->rhs;
    emit_constant(obj, sym, &sub);
}

static void literal_value(Object *obj, Symbol *sym, Part *a, Node *expr) {
    Node *init = expr->lhs;
    Var *literal = expr->rhs->var;
    if (!init) {
        copy_literal(obj, sym, a, literal->sym);
    } else if (init->kind == N_STMT_EXPR) {
        for (Node *s = init->body; s; s = s->next) {
            if (s->kind != N_EXPR || !s->lhs)
                error_tok(s->tok, "initializer is not a compile-time constant");
            literal_store(obj, sym, a, literal, s->lhs);
        }
    } else {
        literal_store(obj, sym, a, literal, init);
    }
}

static void emit_static(Object *obj, Symbol *sym, Part *a, int inherited) {
    size_t off = sym->value + a->offset;
    Section *section = &obj->sec[sym->sec];
    unsigned char *dst = section->buf.data + off;
    bool bitfield = a->field && a->field->bitfield;
    if (inherited >= 0 && !bitfield && (a->tok || a->ty->kind == TY_UNION)) {
        forget_relocs(&section->relocs, inherited, off, a->ty->size);
        memset(dst, 0, a->ty->size);
        inherited = -1;
    }
    if (a->str) {
        memcpy(dst, a->str->data, string_bytes(a));
    } else if (a->expr) {
        Node *e = literal_source(a->expr);
        if (e->kind == N_COMPOUND && literal_compatible(e->ty, a->ty) &&
            (extensions() || (!e->lhs && !bitfield))) {
            inherited = section->relocs.len;
            literal_value(obj, sym, a, e);
        } else {
            emit_constant(obj, sym, a);
        }
    }
    if (a->children)
        for (Part *c = a->children->head; c; c = c->next)
            emit_static(obj, sym, c, inherited);
}

/* Only positive floating zero has an all-zero object representation.
   Preserve both signs of e.g. CMPLX(-0.0, +0.0), including in ranges. */
static bool zero_literal(Node *e) {
    while (e->kind == N_CAST)
        e = e->lhs;
    if (e->kind == N_COMPLEX)
        return zero_literal(e->lhs) && zero_literal(e->rhs);
    if (e->kind == N_FLOAT)
        return e->fval == 0 && !(((unsigned char *)&e->fval)[9] & 128);
    return e->kind == N_INT && !e->val && (!int128(e->ty) || !e->hi);
}

/* Zero-filled static objects can be arbitrarily sparse; keep them in .bss
   without ever allocating a byte per array element. */
static bool trivial_zero(Part *a) {
    if (a->str || (a->expr && !zero_literal(a->expr)))
        return false;
    if (a->children)
        for (Part *c = a->children->head; c; c = c->next)
            if (!trivial_zero(c))
                return false;
    return true;
}

/* Detect complete contiguous stores without assuming anything about record
   padding or the storage units occupied by bit-fields. */
static bool full_write(Part *a) {
    if (a->expr && !a->children)
        return true;
    if (a->str)
        return string_bytes(a) == (size_t)a->ty->size;
    size_t bytes = 0;
    if (a->children) {
        for (Part *c = a->children->head; c; c = c->next) {
            if ((c->field && c->field->bitfield) || !full_write(c))
                return false;
            bytes += c->ty->size;
        }
    }
    return bytes == (size_t)a->ty->size;
}

static bool constant_list(Part *a, size_t *stores) {
    if (a->ty->is_volatile || a->ty->is_atomic)
        return false;
    if (a->expr) {
        Constant v;
        if (!scalar(a->ty) || !evaluate(a->expr, &v) || v.sym)
            return false;
        *stores += is_complex(a->ty) ? 2 : 1;
    }
    if (a->str)
        (*stores)++;
    if (a->children)
        for (Part *c = a->children->head; c; c = c->next)
            if (!constant_list(c, stores))
                return false;
    return true;
}

static void append_op(Init *l, Node *expr) {
    Node *stmt = node(N_EXPR, ty_void, expr->tok);
    stmt->lhs = expr;
    if (l->tail)
        l->tail->next = stmt;
    else
        l->head = stmt;
    l->tail = stmt;
}

static Node *target(Init *l, Part *a) {
    Token *t = a->tok ? a->tok : l->var->tok;
    Node *base = ref_var(l->var, t);
    if (!a->parent)
        return base;
    /* Fold the entire constant path, including any array subscripts, into
       one byte displacement. Keep the bit-field metadata for masked stores. */
    Field *f = NEW(Field);
    if (a->field)
        *f = *a->field;
    f->offset = a->offset;
    f->ty = a->ty;
    return member(base, f, t);
}

static Node *clear_part(Init *l, Part *a) {
    Node *n = node(N_ZERO, ty_void, a->tok ? a->tok : l->var->tok);
    n->lhs = target(l, a);
    n->bytes = a->ty->size;
    return n;
}

static Node *copy_part(Init *l, Part *a, Var *src, size_t count) {
    Node *copy = node(N_COPY, ty_void, a->tok);
    copy->lhs = target(l, a);
    copy->rhs = ref_var(src, a->tok);
    copy->bytes = count;
    return copy;
}

static Var *template_data(Parser *p, Type *ty, Token *where) {
    Var *src = static_var(p, NULL, ty);
    src->tok = where;
    src->defined = true;
    Symbol *s = src->sym;
    s->kind = SYM_OBJECT;
    s->sec = SEC_RODATA;
    s->size = ty->size;
    s->value = section_alloc(p->obj, s->sec, s->size, ty->align);
    return src;
}

static void emit_fills(Init *l, Part *root, Symbol *dst) {
    for (Fill *f = l->fills; f; f = f->next) {
        Type *base = root->ty->base;
        size_t bytes = f->count * base->size;
        unsigned char *data;
        if (dst) {
            data = l->p->obj->sec[dst->sec].buf.data + dst->value + f->offset;
        } else {
            Part span = { .parent = root, .tok = f->tok, .offset = f->offset,
                          .ty = array_of(base, f->count) };
            Var *src = template_data(l->p, span.ty, f->tok);
            data = l->p->obj->sec[SEC_RODATA].buf.data + src->sym->value;
            append_op(l, copy_part(l, &span, src, bytes));
        }
        memcpy(data, f->pattern, base->size);
        for (size_t n = base->size; n < bytes; n *= 2)
            memcpy(data + n, data, n < bytes - n ? n : bytes - n);
    }
}

static Node *local_value(Init *l, Part *a) {
    if (!l->repeated.len)
        return a->expr;
    Repeated *r = map_getn(&l->repeated, (const char *)&a->expr, sizeof(a->expr));
    if (!r)
        return a->expr;
    if (!r->saved) {
        r->saved = local_var(l->p, NULL, a->expr->ty);
        r->saved->tok = a->tok;
        append_op(l, assignment(ref_var(r->saved, a->tok), a->expr, a->tok, true));
    }
    return ref_var(r->saved, a->tok);
}

static void emit_local(Init *l, Part *a) {
    /* A later member designation replaces a whole-record expression in an
       automatic initializer. A nested brace list, by contrast, initialized
       individual members so the other leaves of that list still apply. */
    if (a->str) {
        Var *src = string_var(l->p, a->str, a->tok);
        append_op(l, copy_part(l, a, src, string_bytes(a)));
    } else if (a->expr && !a->children) {
        Node *n = assignment(target(l, a), local_value(l, a), a->tok, true);
        append_op(l, n);
    }
    if (a->children)
        for (Part *c = a->children->head; c; c = c->next)
            emit_local(l, c);
}

static void complete_array(Part *a, Token *where) {
    int64_t n = a->children ? a->children->extent : 0;
    if (a->str)
        n = a->str->len;
    if (a->expr)
        n = a->expr->ty->len;
    Type *ty = copy_type(a->ty); /* never complete a shared typedef */
    if (n < 0 || (ty->base->size && n > INT32_MAX / ty->base->size))
        error_tok(where, "initialized array exceeds the target size limit");
    ty->len = n;
    ty->size = n * ty->base->size;
    a->ty = ty;
}

Node *initializer(Parser *p, Var *v) {
    Type *ty = v->ty;
    Token *start = p->tok;
    if (variably_sized(ty))
        error_tok(start, "variable length array cannot be initialized");
    if ((ty->size < 0 && (ty->kind != TY_ARRAY || ty->base->size < 0)) || ty->kind == TY_FUNC)
        error_tok(start, "invalid initializer for incomplete type '%s'", type_name(ty));
    if (ty->size > INT32_MAX)
        error_tok(start, "initialized object exceeds the target size limit");

    Part root = {0};
    Init l = {0};
    l.p = p;
    l.var = v;
    root.ty = ty;
    Var *locals = p->fn ? p->fn->locals : NULL;
    value(&l, &root, false);
    /* Temporaries used only to form a static initializer need no frame. */
    if (p->fn && v->sym)
        p->fn->locals = locals;
    if (ty->kind == TY_ARRAY && ty->len < 0) {
        complete_array(&root, start);
        v->ty = ty = root.ty;
    }
    size_t size = ty->size;
    if (ty->kind == TY_STRUCT && ty->flexible && root.children) {
        /* GNU permits a static object to carry trailing elements of its
           flexible member. Its C type and sizeof stay unchanged. */
        for (Part *a = root.children->head; a; a = a->next) {
            if (a->ty->size >= 0)
                continue;
            if (!v->sym)
                error_tok(start, "flexible array initializer requires static storage");
            complete_array(a, start);
            size += a->ty->size;
        }
    }

    if (v->sym) {
        Symbol *s = v->sym;
        bool zero = !size || (!l.fills && trivial_zero(&root));
        if (!zero && root.expr && extensions()) {
            /* Keep large zero-filled literal values in .bss. An array
               decayed to a pointer is an address, not a literal copy. */
            Node *e = literal_source(root.expr);
            if (e->kind == N_COMPOUND && literal_compatible(e->ty, ty))
                zero = e->lhs ? e->lhs->kind == N_ZERO : nobits(e->rhs->var->sym->sec);
        }
        s->size = size;
        if (s->kind == SYM_TLS)
            s->sec = zero ? SEC_TBSS : SEC_TDATA;
        else if (opt.relro && !zero && s->readonly && !s->section_name &&
                 !object_element(ty)->is_volatile && !object_element(ty)->is_atomic)
            s->sec = SEC_RODATA;
        else
            s->sec = zero ? SEC_BSS : SEC_DATA;
        int align = v->align > ty->align ? v->align : ty->align;
        s->alignment = align;
        s->value = section_alloc(p->obj, s->sec, s->size, align);
        /* Remember only literal data. An address converted to an integer
           still needs a relocation and cannot be substituted by its addend. */
        if (opt.optimize && ty->is_const && !ty->is_volatile && !ty->is_atomic &&
            integer(ty) && !int128(ty) && s->local && s->kind == SYM_OBJECT &&
            !s->weak && !s->alias && !s->section_name && root.expr) {
            Constant c;
            if (evaluate(root.expr, &c) && !c.sym) {
                v->has_integer_init = true;
                v->integer_init = c.i;
            }
        }
        if (!nobits(s->sec)) {
            Vec *refs = &p->obj->sec[s->sec].relocs;
            int first = refs->len;
            emit_fills(&l, &root, s);
            emit_static(p->obj, s, &root, -1);
            s->relro = s->readonly && s->sec == SEC_DATA && refs->len > first;
            /* Keep the actual initializer for address uses. Plain reads of
               a private, immutable pointer can use its relocation directly. */
            if (opt.optimize && s->local && s->discardable && s->kind == SYM_OBJECT &&
                ty->kind == TY_PTR && ty->is_const && !ty->is_volatile && !ty->is_atomic &&
                refs->len == first + 1) {
                Reloc *r = refs->data[first];
                if (r->type == REL_64 && r->offset == s->value && r->sym &&
                    r->sym->kind == SYM_OBJECT && r->sym->local && (int32_t)r->addend == r->addend)
                    v->pointer_init = r;
            }
        }
        return NULL;
    }

    if (root.expr)
        return assignment(target(&l, &root), root.expr, start, true);
    if (!l.fills && trivial_zero(&root))
        return clear_part(&l, &root);

    /* Large dense automatic constants need one copy rather than a store and
       several AST nodes per element. Keep sparse lists as zero + stores. */
    size_t stores = 0;
    for (Fill *f = l.fills; f; f = f->next)
        stores += f->count;
    if (root.children && ty->size >= 8 && constant_list(&root, &stores) &&
        stores >= 8 && (size_t)ty->size <= stores * 16) {
        Var *src = template_data(p, ty, start);
        emit_fills(&l, &root, src->sym);
        emit_static(p->obj, src->sym, &root, -1);
        return copy_part(&l, &root, src, ty->size);
    }
    if (l.fills || !full_write(&root))
        append_op(&l, clear_part(&l, &root));
    emit_fills(&l, &root, NULL);
    emit_local(&l, &root);
    if (!l.head || l.head == l.tail)
        return l.head ? l.head->lhs : NULL;
    Node *seq = node(N_STMT_EXPR, ty_void, start);
    seq->body = l.head;
    return seq;
}

Node *compound_literal(Parser *p, Type *ty, Token *where) {
    Var *v = p->fn ? local_var(p, NULL, ty) : static_var(p, NULL, ty);
    v->tok = where;
    v->defined = true;
    Node *init = initializer(p, v);
    Node *n = node(N_COMPOUND, v->ty, where);
    n->lhs = init;
    n->rhs = ref_var(v, where);
    return n;
}
