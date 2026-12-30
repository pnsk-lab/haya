#include "ast.h"

/* Start with the x86-64 SysV data model. A driver invocation selects one
   target before parsing any translation units (including parallel ones). */
#define PRIMITIVE(name, k, bytes, alignment, unsig)                        \
    static Type obj_##name = { .kind = k, .size = bytes,                  \
                              .align = alignment, .is_unsigned = unsig }; \
    static Type ptr_##name = { .kind = TY_PTR, .size = 8, .align = 8,     \
                               .is_unsigned = true, .base = &obj_##name };\
    Type *ty_##name = &obj_##name

PRIMITIVE(void,    TY_VOID,    -1,  1, false);
PRIMITIVE(bool,    TY_BOOL,     1,  1, true);
PRIMITIVE(char,    TY_CHAR,     1,  1, false);
PRIMITIVE(schar,   TY_SCHAR,    1,  1, false);
PRIMITIVE(uchar,   TY_UCHAR,    1,  1, true);
PRIMITIVE(short,   TY_SHORT,    2,  2, false);
PRIMITIVE(ushort,  TY_USHORT,   2,  2, true);
PRIMITIVE(int,     TY_INT,      4,  4, false);
PRIMITIVE(uint,    TY_UINT,     4,  4, true);
PRIMITIVE(long,    TY_LONG,     8,  8, false);
PRIMITIVE(ulong,   TY_ULONG,    8,  8, true);
PRIMITIVE(llong,   TY_LLONG,    8,  8, false);
PRIMITIVE(ullong,  TY_ULLONG,   8,  8, true);
PRIMITIVE(i128,    TY_I128,    16, 16, false);
PRIMITIVE(u128,    TY_U128,    16, 16, true);
PRIMITIVE(float,   TY_FLOAT,    4,  4, false);
PRIMITIVE(double,  TY_DOUBLE,   8,  8, false);
PRIMITIVE(ldouble, TY_LDOUBLE, 16, 16, false);

static Type obj_cfloat = { .kind = TY_CFLOAT, .size = 8, .align = 4, .base = &obj_float };
static Type obj_cdouble = { .kind = TY_CDOUBLE, .size = 16, .align = 8, .base = &obj_double };
static Type obj_cldouble = { .kind = TY_CLDOUBLE, .size = 32, .align = 16, .base = &obj_ldouble };
Type *ty_cfloat = &obj_cfloat, *ty_cdouble = &obj_cdouble, *ty_cldouble = &obj_cldouble;

/* Only immutable pointees with process lifetime can share pointer types. */
static Type *const builtin_ptr[] = {
    &ptr_void, &ptr_bool, &ptr_char, &ptr_schar, &ptr_uchar, &ptr_short,
    &ptr_ushort, &ptr_int, &ptr_uint, &ptr_long, &ptr_ulong, &ptr_llong,
    &ptr_ullong, &ptr_i128, &ptr_u128, &ptr_float, &ptr_double, &ptr_ldouble
};

void init_ilp32_types(void) {
    for (size_t i = 0; i < COUNT(builtin_ptr); i++)
        builtin_ptr[i]->size = builtin_ptr[i]->align = 4;
    ty_long->size = ty_ulong->size = 4;
    ty_long->align = ty_ulong->align = 4;
    ty_llong->align = ty_ullong->align = ty_double->align = ty_cdouble->align = 4;
    ty_ldouble->size = 12;
    ty_cldouble->size = 24;
    ty_ldouble->align = ty_cldouble->align = 4;
}

/* On i386, double and long long have 4-byte ABI alignment in records and
   arrays. GNU __alignof__ reports the preferred 8-byte alignment of a
   standalone object unless a typedef specifies an alignment explicitly. */
int preferred_align(Type *ty) {
    if (!ilp32())
        return ty->align;
    while (ty->kind == TY_ARRAY && !ty->explicit_align)
        ty = ty->base;
    if (ty->align == 4 && !ty->explicit_align &&
        (ty->kind == TY_LLONG || ty->kind == TY_ULLONG ||
         ty->kind == TY_DOUBLE || ty->kind == TY_CDOUBLE ||
         (ty->kind == TY_ENUM && ty->size == 8)))
        return 8;
    return ty->align;
}

Type *complex_of(Type *real) {
    if (real->kind == TY_FLOAT) return ty_cfloat;
    if (real->kind == TY_DOUBLE) return ty_cdouble;
    if (real->kind == TY_LDOUBLE) return ty_cldouble;
    fatal("invalid complex component type");
}

bool integer(Type *ty) {
    return (ty->kind >= TY_BOOL && ty->kind <= TY_U128) || ty->kind == TY_ENUM;
}

bool floating(Type *ty) {
    return ty->kind >= TY_FLOAT && ty->kind <= TY_LDOUBLE;
}

bool arithmetic(Type *ty) {
    return integer(ty) || floating(ty) || is_complex(ty);
}

bool scalar(Type *ty) {
    return ty->kind == TY_PTR || arithmetic(ty);
}

bool aggregate(Type *ty) {
    return ty->kind == TY_STRUCT || ty->kind == TY_UNION;
}

bool variably_sized(Type *ty) {
    while (ty->kind == TY_ARRAY) {
        if (ty->len == -2)
            return true;
        ty = ty->base;
    }
    return false;
}

Type *new_type(TypeKind kind, int64_t size, int align) {
    Type *ty = NEW(Type);
    ty->kind = kind;
    ty->size = size;
    ty->align = align;
    ty->is_unsigned = kind == TY_PTR || kind == TY_BOOL || kind == TY_UCHAR ||
                      kind == TY_USHORT || kind == TY_UINT || kind == TY_ULONG ||
                      kind == TY_ULLONG || kind == TY_U128;
    return ty;
}

static Type *canonical(Type *ty) {
    return ty->origin ? ty->origin : ty;
}

Type *copy_type(Type *ty) {
    Type *t = NEW(Type);
    *t = *ty;
    t->origin = canonical(ty);
    t->copies = NULL;
    /* E.g. "const struct S *p;" before struct S is defined. */
    if ((aggregate(ty) || ty->kind == TY_ENUM) && ty->size < 0) {
        t->copies = t->origin->copies;
        t->origin->copies = t;
    }
    return t;
}

void complete_type(Type *ty) {
    while (ty->copies) {
        Type *copy = ty->copies;
        ty->copies = copy->copies;
        copy->copies = NULL;
        copy->fields = ty->fields;
        copy->base = ty->base;
        copy->is_unsigned = ty->is_unsigned;
        copy->size = ty->size;
        if (copy->align < ty->align)
            copy->align = ty->align;
        copy->packed = ty->packed;
        if (aggregate(ty))
            copy->flexible = ty->flexible;
        if (ty->kind == TY_UNION)
            copy->transparent |= ty->transparent;
    }
}

Type *pointer_to(Type *ty) {
    if (ty->kind < COUNT(builtin_ptr) && builtin_ptr[ty->kind]->base == ty)
        return builtin_ptr[ty->kind];
    Type *p = new_type(TY_PTR, ptr_void.size, ptr_void.align);
    p->base = ty;
    return p;
}

Type *array_of(Type *ty, int64_t len) {
    int64_t size;
    if (len == -1 || ty->size < 0) {
        size = -1;
    } else if (len == -2) {
        size = 0;
    } else {
        int64_t max_size = ilp32() ? INT32_MAX : INT64_MAX;
        if (len < 0 || (ty->size && len > max_size / ty->size))
            fatal("array size exceeds the target address range");
        size = ty->size * len;
    }
    Type *arr = new_type(TY_ARRAY, size, ty->align);
    arr->base = ty;
    arr->len = len;
    return arr;
}

Type *function_of(Type *ret) {
    Type *fn = new_type(TY_FUNC, -1, 1);
    fn->base = ret;
    fn->regparm = opt.regparm;
    return fn;
}

static bool qualified(Type *ty) {
    return ty->is_const || ty->is_volatile || ty->is_atomic || ty->is_restrict;
}

Type *unqualified(Type *ty) {
    if (!qualified(ty))
        return ty;
    Type *origin = canonical(ty);
    if (!qualified(origin) && origin->align == ty->align && origin->base == ty->base &&
        origin->transparent == ty->transparent &&
        origin->explicit_align == ty->explicit_align &&
        origin->len == ty->len && origin->size == ty->size)
        return origin;
    Type *t = copy_type(ty);
    t->is_const = t->is_volatile = t->is_restrict = t->is_atomic = false;
    return t;
}

static Type *inherit_cv(Type *ty, Type *container) {
    if ((!container->is_const || ty->is_const) &&
        (!container->is_volatile || ty->is_volatile))
        return ty;
    Type *t = copy_type(ty);
    if (ty->kind == TY_ARRAY) {
        t->base = inherit_cv(ty->base, container);
    } else {
        t->is_const |= container->is_const;
        t->is_volatile |= container->is_volatile;
    }
    return t;
}

Type *decayed(Type *ty) {
    if (ty->kind == TY_ARRAY)
        return pointer_to(inherit_cv(ty->base, ty));
    if (ty->kind == TY_FUNC)
        return pointer_to(ty);
    return unqualified(ty);
}

Type *promote(Type *ty) {
    if (ty->kind == TY_ENUM)
        ty = ty->base ? ty->base : ty_int;
    if (ty->kind >= TY_BOOL && ty->kind < TY_INT)
        return ty_int;
    return unqualified(ty);
}

Type *common_type(Type *a, Type *b) {
    if (is_complex(a) || is_complex(b))
        return complex_of(common_type(is_complex(a) ? a->base : a, is_complex(b) ? b->base : b));
    if (a->kind == TY_LDOUBLE || b->kind == TY_LDOUBLE)
        return ty_ldouble;
    if (a->kind == TY_DOUBLE || b->kind == TY_DOUBLE)
        return ty_double;
    if (a->kind == TY_FLOAT || b->kind == TY_FLOAT)
        return ty_float;
    a = promote(a);
    b = promote(b);
    /* Integer kinds are ordered by rank, signed before unsigned within
       each pair. Equal width does not imply equal rank. */
    if (a->kind < b->kind) {
        Type *tmp = a;
        a = b;
        b = tmp;
    }
    if (a->is_unsigned || !b->is_unsigned || a->size > b->size)
        return a;
    if (a->kind == TY_I128)
        return ty_u128;
    return a->kind == TY_LLONG ? ty_ullong : ty_ulong;
}

static bool compatible_nested(Type *a, Type *b) {
    return a->is_const == b->is_const && a->is_volatile == b->is_volatile &&
           a->is_restrict == b->is_restrict && a->is_atomic == b->is_atomic &&
           compatible(a, b);
}

static bool compatible_functions(Type *a, Type *b) {
    if (a->ms_abi != b->ms_abi || !compatible(a->base, b->base))
        return false;
    if (ilp32() && (a->regparm != b->regparm || a->explicit_regparm != b->explicit_regparm))
        return false;
    if (a->oldstyle && b->oldstyle)
        return true;
    if (a->oldstyle || b->oldstyle) {
        /* A prototype must agree with an unprototyped call after the
           default argument promotions. Parameters are already adjusted. */
        Type *old = a->oldstyle ? a : b;
        Type *proto = a->oldstyle ? b : a;
        if (proto->variadic)
            return false;
        Param *decl = old->params;
        for (Param *p = proto->params; p; p = p->next) {
            if (old->params && !decl)
                return false;
            Type *arg = decl ? decl->ty : p->ty;
            Type *promoted = arg->kind == TY_FLOAT ? ty_double : promote(arg);
            if (!compatible(p->ty, promoted))
                return false;
            if (decl)
                decl = decl->next;
        }
        return !decl;
    }
    if (a->variadic != b->variadic)
        return false;
    Param *p = a->params, *q = b->params;
    while (p && q) {
        if (!compatible(p->ty, q->ty))
            return false;
        p = p->next;
        q = q->next;
    }
    return !p && !q;
}

bool compatible(Type *a, Type *b) {
    if (a == b)
        return true;
    if (a->kind != b->kind) {
        if (a->kind == TY_ENUM && a->base)
            return compatible(a->base, b);
        if (b->kind == TY_ENUM && b->base)
            return compatible(a, b->base);
        return false;
    }
    switch (a->kind) {
    case TY_STRUCT:
    case TY_UNION:
    case TY_ENUM:
        return canonical(a) == canonical(b);
    case TY_ARRAY:
        if (a->len >= 0 && b->len >= 0 && a->len != b->len)
            return false;
        return compatible_nested(a->base, b->base);
    case TY_PTR:
        return compatible_nested(a->base, b->base);
    case TY_FUNC:
        return compatible_functions(a, b);
    default:
        return true;
    }
}

/* Build a C abstract declarator from the outside in. Parenthesize a
   pointer only when the next layer is an array or a function. */
static char *describe(Type *ty, char *decl) {
    static char *names[] = {
        "void", "_Bool", "char", "signed char", "unsigned char", "short",
        "unsigned short", "int", "unsigned int", "long", "unsigned long",
        "long long", "unsigned long long", "__int128", "unsigned __int128",
        "float", "double", "long double"
    };
    char *quals = qualified(ty)
        ? format("%s%s%s%s", ty->is_const ? "const " : "",
                 ty->is_volatile ? "volatile " : "", ty->is_restrict ? "restrict " : "",
                 ty->is_atomic ? "_Atomic " : "")
        : "";
    if (ty->kind == TY_PTR) {
        char *s = format("*%s%s", quals, decl);
        if (!*decl && *quals)
            s[strlen(s) - 1] = '\0';
        if (ty->base->kind == TY_ARRAY || ty->base->kind == TY_FUNC)
            s = format("(%s)", s);
        return describe(ty->base, s);
    }
    if (ty->kind == TY_ARRAY) {
        char *len = ty->len == -1 ? "" : ty->len == -2 ? "*" :
                    format("%lld", (long long)ty->len);
        return describe(inherit_cv(ty->base, ty), format("%s[%s]", decl, len));
    }
    if (ty->kind == TY_FUNC) {
        Buf b = {0};
        if (ty->ms_abi)
            prints(&b, "__attribute__((ms_abi)) ");
        prints(&b, "%s(", decl);
        if (!ty->params && !ty->oldstyle)
            prints(&b, "void");
        for (Param *p = ty->params; p; p = p->next) {
            if (p != ty->params)
                prints(&b, ", ");
            prints(&b, "%s", type_name(p->ty));
        }
        if (ty->variadic)
            prints(&b, ", ...");
        byte(&b, ')');
        return describe(ty->base, cstr(&b));
    }
    char *base;
    if (is_complex(ty)) {
        base = format("%s _Complex", names[ty->base->kind]);
    } else if (aggregate(ty) || ty->kind == TY_ENUM) {
        char *kind = ty->kind == TY_STRUCT ? "struct" : ty->kind == TY_UNION ? "union" : "enum";
        base = format("%s %s", kind, ty->tag ? spelling(ty->tag) : "<anonymous>");
    } else {
        base = names[ty->kind];
    }
    return format("%s%s%s%s", quals, base, *decl ? " " : "", decl);
}

char *type_name(Type *ty) {
    return describe(ty, "");
}

static int maximum(int a, int b) {
    return a > b ? a : b;
}

static int cap_align(int align, int pack) {
    return pack && pack < align ? pack : align;
}

/* C11 anonymous structures and unions promote names into the enclosing
   scope. Keep the actual tree for designated initialization and the ABI. */
static void check_names(Map *names, Field *field) {
    if (field->name) {
        Token *id = field->name;
        if (map_setn(names, id->text, id->len, field))
            error_tok(id, "duplicate member '%s'", spelling(id));
    } else if (!field->bitfield && aggregate(field->ty)) {
        for (Field *f = field->ty->fields; f; f = f->next)
            check_names(names, f);
    }
}

void layout_record(Type *ty, int pack, int requested_align, Token *where) {
    int alignment = maximum(1, requested_align);
    size_t max_size = ilp32() ? INT32_MAX : INT64_MAX;
    bool is_union = ty->kind == TY_UNION;
    size_t bytes = 0;
    int bits = 0;  /* occupied low bits of the next byte */
    Map names = {0};
    for (Field *f = ty->fields; f; f = f->next) {
        Type *member = f->ty;
        Token *at = f->name ? f->name : where;
        for (Type *t = member; t->kind == TY_PTR || t->kind == TY_ARRAY; t = t->base)
            if (t->kind == TY_ARRAY && t->len == -2)
                error_tok(at, "member has variably modified type");
        bool flexible = member->kind == TY_ARRAY && member->len == -1;
        if (flexible) {
            if (is_union || f->next || !names.len || member->base->size < 0)
                error_tok(at, "flexible array must follow a named member and end a struct");
        } else if (member->size < 0 || member->kind == TY_FUNC) {
            error_tok(at, "invalid or incomplete member type '%s'", type_name(member));
        }
        check_names(&names, f);

        bool packed = ty->packed || f->packed;
        int natural = member->align;
        int align = cap_align(maximum(packed ? 1 : natural, f->align), pack);
        size_t start = is_union ? 0 : bytes;
        int bit = is_union ? 0 : bits;
        if (!f->bitfield) {
            f->align = align; /* GNU __alignof__(object.member) */
            alignment = maximum(alignment, align);
            start = align_up(start + (bit != 0), align);
            bit = 0;
            f->offset = start;
            if (!flexible)
                start += member->size;
        } else {
            int width = f->bit_width;
            if (!integer(member))
                error_tok(at, "bit-field must have integer type");
            if (member->is_atomic)
                error_tok(at, "bit-field cannot have atomic type");
            if (width > 64)
                error_tok(at, "bit-fields wider than 64 bits are not supported");
            int capacity = member->kind == TY_BOOL ? 1 : (int)member->size * 8;
            if (width < 0 || width > capacity || (!width && f->name))
                error_tok(at, "invalid bit-field width %d for '%s'", width, type_name(member));

            /* SysV packs adjacent fields into the current allocation unit
               of the declared type. A zero-width field starts a fresh unit
               even under #pragma pack, without raising record alignment. */
            if (!width) {
                start = align_up(start + (bit != 0), maximum(natural, f->align));
                bit = 0;
            } else {
                /* A complete scalar field at a suitable byte boundary can
                   use its own mode even if a typedef changes its alignment.
                   Test the original position before field-specific padding. */
                bool whole = !bit && width >= 8 && !(width & (width - 1)) &&
                             !(start & (width / 8 - 1));
                if (f->name) {
                    /* With #pragma pack, a named bit-field contributes
                       its capped natural alignment even when packed. */
                    if (pack)
                        align = maximum(align, cap_align(natural, pack));
                    if (whole && !packed) {
                        int mode = ilp32() && width == 64 && !f->align ? 4 : width / 8;
                        align = maximum(align, cap_align(mode, pack));
                    }
                    alignment = maximum(alignment, align);
                }
                if (f->align) {
                    start = align_up(start + (bit != 0), cap_align(f->align, pack));
                    bit = 0;
                }
                /* A 64-bit i386 unit can start at any 4-byte boundary. */
                if (!packed && !pack && !whole &&
                    (natural > member->size ||
                     (start % natural) * 8 + bit + width > (size_t)member->size * 8)) {
                    start = align_up(start + (bit != 0), natural);
                    bit = 0;
                }
            }
            f->offset = start;
            f->bit_offset = bit;
            bit += width;
            start += bit / 8;
            bit %= 8;
        }
        if (start > max_size)
            error_tok(at, "record size exceeds the target address range");
        if (is_union) {
            size_t end = start + (bit != 0);
            if (end > bytes)
                bytes = end;
        } else {
            bytes = start;
            bits = bit;
        }
    }
    bytes = align_up(bytes + (bits != 0), alignment);
    if (bytes > max_size)
        error_tok(where, "record size exceeds the target address range");
    ty->size = bytes;
    ty->align = alignment;
    complete_type(ty);
}

Field *find_field(Type *ty, Token *name) {
    for (Field *f = ty->fields; f; f = f->next) {
        if (f->name) {
            if (f->name->len == name->len && !memcmp(f->name->text, name->text, name->len))
                return f;
        } else if (!f->bitfield && aggregate(f->ty)) {
            Field *inner = find_field(f->ty, name);
            if (inner) {
                Field *result = NEW(Field);
                *result = *inner;
                result->next = NULL;
                result->offset += f->offset;
                result->ty = inherit_cv(inner->ty, f->ty);
                return result;
            }
        }
    }
    return NULL;
}
