#include "parse.h"

/* The invocation parser is entered just after '('. Every helper leaves
   the closing ')' to builtin_expr. Ordinary calls use parse_call instead. */
static Node *intrinsic(Builtin op, Type *ty, Node *args, Token *t) {
    Node *n = node(N_BUILTIN, ty, t);
    n->builtin = op;
    n->lhs = args;
    return n;
}

static Node *offset_expr(Parser *p, Token *t) {
    Type *ty = type_name_at(p);
    expect(p, ',');
    Type *size = size_type();
    Node *offset = num(0, size, t);
    do {
        Token *name = ident(p);
        if (!aggregate(ty) || ty->size < 0)
            error_tok(name, "offsetof requires a complete struct or union");
        Field *f = find_field(ty, name);
        if (!f)
            error_tok(name, "no member named '%s' in '%s'", spelling(name), type_name(ty));
        if (f->bitfield)
            error_tok(name, "cannot compute the offset of a bit-field");
        offset = binary(N_ADD, offset, num(f->offset, size, name), name);
        ty = f->ty;
        while (eat(p, '[')) {
            if (ty->kind != TY_ARRAY)
                error_tok(name, "offsetof subscript requires an array member");
            ty = ty->base;
            Node *index = expression(p);
            if (!integer(index->ty))
                error_tok(index->tok, "array subscript must be an integer");
            expect(p, ']');
            Node *bytes = binary(N_MUL, cast(index, size), size_expr(ty, name), name);
            offset = binary(N_ADD, offset, bytes, name);
        }
    } while (eat(p, '.'));
    return offset;
}

static Node *va_pointer(Parser *p, bool writable, bool ms, bool generic) {
    Node *arg = assign_expr(p);
    if (ilp32() || ms || (generic && arg->ty->kind == TY_PTR && arg->ty->ms_cursor)) {
        /* i386 and MS x64 pass a cursor by value. Only operations which advance
           or replace the cursor need its address. */
        if (!writable)
            arg = decay(arg);
        if (!compatible(arg->ty, pointer_to(ty_char)))
            error_tok(arg->tok, "expected a va_list");
        if (!writable)
            return arg;
        if (arg->ty->is_const)
            error_tok(arg->tok, "cannot modify a const va_list");
        return unary(N_ADDR, arg, arg->tok);
    }
    arg = decay(arg);
    Type *ty = arg->ty;
    if (ty->kind != TY_PTR || ty->base->kind != TY_STRUCT || ty->base->size != 24 ||
        !ty->base->tag || !equal(ty->base->tag, "__haya_va_tag"))
        error_tok(arg->tok, "expected a va_list");
    if (writable && ty->base->is_const)
        error_tok(arg->tok, "cannot modify a const va_list");
    return arg;
}

static Node *va_expr(Parser *p, Token *t, NodeKind op, bool ms) {
    Node *n = node(op, ty_void, t);
    n->lhs = va_pointer(p, true, ms, op == N_VA_ARG);
    if (op == N_VA_END)
        return n;
    expect(p, ',');
    if (op == N_VA_COPY) {
        n->rhs = va_pointer(p, false, ms, false);
    } else if (op == N_VA_ARG) {
        Type *ty = type_name_at(p);
        if (ty->size < 0 || ty->kind == TY_VOID || ty->kind == TY_FUNC || ty->kind == TY_ARRAY)
            error_tok(t, "va_arg requires a complete non-array object type");
        n->ty = ty;
    } else {
        if (!p->fn || !p->fn->var->ty->variadic)
            error_tok(t, "va_start requires a variadic function");
        if (ms != p->fn->var->ty->ms_abi)
            error_tok(t, "va_start does not match the function calling convention");
        p->fn->uses_va = true;
        /* SysV calculates both cursors from the named parameter classes.
           The source-level last parameter needs no second evaluation. */
        p->unevaluated++;
        assign_expr(p);
        p->unevaluated--;
    }
    return n;
}

/* Keep the effects of ignored arguments, such as a runtime memory order.
   A literal order or other known constant needs no generated instructions. */
static Node *effect(Node *prefix, Node *e, Token *t) {
    Constant c;
    return evaluate(e, &c) ? prefix : comma(prefix, e, t);
}

static Node *order_effect(Parser *p, Node *prefix) {
    Node *e = assign_expr(p);
    if (!integer(e->ty))
        error_tok(e->tok, "atomic memory order must be an integer");
    return effect(prefix, e, e->tok);
}

static bool lock_free_size(int64_t size) {
    return size == 1 || size == 2 || size == 4 || size == 8;
}

/* Evaluate a nonconstant expression just once when lowering a builtin to
   multiple ordinary operations. The resulting temporary is a plain value. */
static Node *capture(Parser *p, Node *e, Node **prefix, Token *t) {
    if (!p->fn || evaluate(e, NULL))
        return e;
    Var *v = local_var(p, NULL, unqualified(e->ty));
    *prefix = comma(*prefix, assignment(ref_var(v, t), e, t, true), t);
    return ref_var(v, t);
}

static Node *lock_free(Parser *p, Token *t, bool always) {
    Node *size = assign_expr(p);
    if (!integer(size->ty))
        error_tok(size->tok, "expected integer size");
    expect(p, ',');
    Node *ptr = assign_expr(p);
    size = cast(size, size_type());
    Node *prefix = always ? NULL : effect(NULL, ptr, t);
    Constant c;
    bool lock_free = !ilp32() || opt.x86_arch >= 686;
    if (evaluate(size, &c) && !c.sym)
        return comma(prefix, num(lock_free && lock_free_size(c.i), ty_bool, t), t);
    if (always)
        error_tok(t, "lock-free size must be a constant");
    if (!lock_free) /* the i386 baseline has no cmpxchg instruction */
        return comma(effect(prefix, size, t), num(0, ty_bool, t), t);
    Node *v = capture(p, size, &prefix, t);
    Node *ok = NULL;
    for (int i = 1; i <= 8; i *= 2) {
        Node *eq = binary(N_EQ, v, num(i, ty_int, t), t);
        ok = ok ? binary(N_LOR, ok, eq, t) : eq;
    }
    return comma(prefix, cast(ok, ty_bool), t);
}

static Node *atomic_expr(Parser *p, Token *t, const char *name, bool c11) {
    static const struct { const char *name; Builtin op; } operations[] = {
        {"load_n", BI_ATOMIC_LOAD}, {"store_n", BI_ATOMIC_STORE},
        {"exchange_n", BI_ATOMIC_XCHG}, {"compare_exchange_n", BI_ATOMIC_CAS},
        {"fetch_add", BI_ATOMIC_ADD}, {"fetch_sub", BI_ATOMIC_SUB},
        {"fetch_and", BI_ATOMIC_AND}, {"fetch_or", BI_ATOMIC_OR}, {"fetch_xor", BI_ATOMIC_XOR}
    };
    if (!strcmp(name, "thread_fence") || !strcmp(name, "signal_fence"))
        return comma(order_effect(p, NULL), intrinsic(BI_FENCE, ty_void, NULL, t), t);
    if (!strcmp(name, "is_lock_free") || !strcmp(name, "always_lock_free"))
        return lock_free(p, t, name[0] == 'a');

    size_t i;
    for (i = 0; i < COUNT(operations); i++)
        if (!strcmp(name, operations[i].name))
            break;
    if (i == COUNT(operations))
        return NULL;

    Builtin op = operations[i].op;
    Node *ptr = decay(assign_expr(p));
    if (ptr->ty->kind != TY_PTR)
        error_tok(ptr->tok, "atomic operation requires a pointer");
    Type *base = ptr->ty->base;
    if (!integer(base) && base->kind != TY_PTR)
        error_tok(ptr->tok, "atomic operation requires an integer or pointer object");
    if (!lock_free_size(base->size))
        error_tok(ptr->tok, "atomic operations support 1, 2, 4 or 8-byte objects");
    if (op != BI_ATOMIC_LOAD && base->is_const)
        error_tok(ptr->tok, "cannot modify a const atomic object");
    Type *ty = unqualified(base);
    Type *result = ty;
    Node *prefix = NULL;
    Node *last = ptr;
    expect(p, ',');
    if (op == BI_ATOMIC_CAS) {
        Node *expected = decay(assign_expr(p));
        if (expected->ty->kind != TY_PTR || !compatible(ty, expected->ty->base) ||
            expected->ty->base->is_const)
            error_tok(expected->tok, "expected pointer to a writable '%s'", type_name(ty));
        ptr->next = expected;
        last = expected;
        result = ty_bool;
        expect(p, ',');
    }
    if (op != BI_ATOMIC_LOAD) {
        Node *value = assign_expr(p);
        if (op == BI_ATOMIC_STORE)
            result = ty_void;
        bool fetch = op == BI_ATOMIC_ADD || op == BI_ATOMIC_SUB ||
                     op == BI_ATOMIC_AND || op == BI_ATOMIC_OR || op == BI_ATOMIC_XOR;
        if (fetch && ty->kind == TY_BOOL)
            error_tok(t, "atomic fetch operation on _Bool");
        if (fetch && ty->kind == TY_PTR) {
            if ((op != BI_ATOMIC_ADD && op != BI_ATOMIC_SUB) || !integer(value->ty))
                error_tok(value->tok, "atomic pointer arithmetic requires an integer displacement");
            value = cast(value, ptrdiff_type());
            /* GNU __atomic_ pointer displacements are raw bytes. */
            if (c11) {
                if (ty->base->kind == TY_VOID || ty->base->kind == TY_FUNC)
                    error_tok(value->tok, "cannot advance a pointer to '%s'", type_name(ty->base));
                value = binary(N_MUL, value, size_expr(ty->base, t), t);
            }
        } else {
            value = convert_assign(ty, value, value->tok);
        }
        last->next = value;
        expect(p, ',');
    }
    if (op == BI_ATOMIC_CAS) {
        /* A strong compare/exchange also satisfies a weak request. */
        prefix = effect(prefix, truth(assign_expr(p)), t);
        expect(p, ',');
        prefix = order_effect(p, prefix);
        expect(p, ',');
    }
    prefix = order_effect(p, prefix);
    return comma(prefix, intrinsic(op, result, ptr, t), t);
}

static Type *float_suffix(const char *name, const char *base) {
    size_t n = strlen(base);
    if (strncmp(name, base, n))
        return NULL;
    if (!name[n]) return ty_double;
    if (!strcmp(name + n, "f")) return ty_float;
    if (!strcmp(name + n, "l")) return ty_ldouble;
    return NULL;
}

/* Construct an x87 extended constant without division by zero or a libm
   dependency. Put the payload in the bits retained at the chosen precision. */
static Node *special_float(Parser *p, Token *t, Type *ty, bool nan) {
    uint64_t significand = (uint64_t)1 << 63;
    if (nan) {
        if (p->tok->kind != TK_STR)
            error_tok(p->tok, "NaN payload must be a literal string");
        StringLit str;
        p->tok = decode_string(p->tok, &str);
        if (str.width != 1)
            error_tok(t, "NaN payload must be a narrow string");
        char *end;
        uint64_t bits = strtoull((char *)str.data, &end, 0);
        if (*end) bits = 0;
        int shift = ty == ty_float ? 40 : ty == ty_double ? 11 : 0;
        significand |= ((uint64_t)1 << 62) | (bits << shift);
    }
    unsigned char bytes[16] = {0};
    memcpy(bytes, &significand, sizeof(significand));
    bytes[8] = 255;
    bytes[9] = 127;
    long double x;
    memcpy(&x, bytes, sizeof(x));
    return real_num(x, ty, t);
}

static Node *fp_input(Parser *p) {
    Node *arg = assign_expr(p);
    if (!floating(arg->ty))
        error_tok(arg->tok, "expected floating-point argument");
    return arg;
}

/* Compare the magnitude to the least normal value of the original type,
   before default argument promotions can change its classification. */
static Node *classify(Parser *p, Token *t, bool normal) {
    Node *category[5];
    if (!normal) {
        for (int i = 0; i < 5; i++) {
            category[i] = convert_assign(ty_int, assign_expr(p), t);
            expect(p, ',');
        }
    }
    Node *prefix = NULL;
    Node *x = capture(p, fp_input(p), &prefix, t);
    Type *ty = unqualified(x->ty);
    long double min = ty->kind == TY_FLOAT ? 0x1p-126L :
                      ty->kind == TY_DOUBLE ? 0x1p-1022L : 0x1p-16382L;
    Node *mag = intrinsic(BI_FABS, ty, x, t);
    Node *large = binary(N_GE, mag, real_num(min, ty, t), t);
    Node *result;
    if (normal) {
        result = binary(N_LAND, intrinsic(BI_ISFINITE, ty_int, x, t), large, t);
    } else {
        /* GCC order: NaN, infinity, normal, subnormal, zero. */
        result = conditional(large, category[2], category[3], t);
        result = conditional(x, result, category[4], t);
        result = conditional(intrinsic(BI_ISINF, ty_int, x, t), category[1], result, t);
        result = conditional(intrinsic(BI_ISNAN, ty_int, x, t), category[0], result, t);
    }
    return comma(prefix, result, t);
}

static Node *fp_compare(Parser *p, Token *t, NodeKind op) {
    Node *a = assign_expr(p);
    expect(p, ',');
    Node *b = assign_expr(p);
    if (!arithmetic(a->ty) || !arithmetic(b->ty) || is_complex(a->ty) || is_complex(b->ty) ||
        (!floating(a->ty) && !floating(b->ty)))
        error_tok(t, "expected a floating-point comparison");
    if (op == N_BITOR) {
        Type *ty = common_type(a->ty, b->ty);
        /* Bitwise OR evaluates both arguments even if the first is NaN. */
        Node *left = intrinsic(BI_ISNAN, ty_int, cast(a, ty), t);
        Node *right = intrinsic(BI_ISNAN, ty_int, cast(b, ty), t);
        return binary(N_BITOR, left, right, t);
    }
    if (op == N_LOR) {
        Node *prefix = NULL;
        a = capture(p, a, &prefix, t);
        b = capture(p, b, &prefix, t);
        Node *less = binary(N_LT, a, b, t);
        Node *greater = binary(N_GT, a, b, t);
        return comma(prefix, binary(N_LOR, less, greater, t), t);
    }
    return binary(op, a, b, t);
}

static Node *builtin_call(Parser *p, Token *t, const char *name) {
    if (!strcmp(name, "constant_p")) {
        p->unevaluated++;
        Node *e = assign_expr(p);
        p->unevaluated--;
        Node *n = intrinsic(BI_CONSTANT_P, ty_int, e, t);
        int64_t value;
        if (fold_builtin(n, &value) && (value || !p->fn))
            return num(value, ty_int, t);
        return n;
    }
    if (!strcmp(name, "va_start")) return va_expr(p, t, N_VA_START, false);
    if (!strcmp(name, "va_arg"))   return va_expr(p, t, N_VA_ARG, false);
    if (!strcmp(name, "va_copy"))  return va_expr(p, t, N_VA_COPY, false);
    if (!strcmp(name, "va_end"))   return va_expr(p, t, N_VA_END, false);
    if (!ilp32() && !strncmp(name, "ms_va_", 6)) {
        if (!strcmp(name + 6, "start")) return va_expr(p, t, N_VA_START, true);
        if (!strcmp(name + 6, "copy"))  return va_expr(p, t, N_VA_COPY, true);
        if (!strcmp(name + 6, "end"))   return va_expr(p, t, N_VA_END, true);
    }
    if (!strcmp(name, "offsetof")) return offset_expr(p, t);
    if (!strcmp(name, "alloca") || !strcmp(name, "alloca_uninitialized")) {
        if (!p->fn && !p->unevaluated)
            error_tok(t, "alloca outside a function");
        Node *n = node(N_ALLOCA, pointer_to(ty_void), t);
        n->lhs = convert_assign(size_type(), assign_expr(p), t);
        return n;
    }
    if (!strcmp(name, "expect") || !strcmp(name, "expect_with_probability")) {
        Node *e = convert_assign(ty_long, assign_expr(p), t);
        expect(p, ',');
        Node *hint = convert_assign(ty_long, assign_expr(p), t);
        if (name[6]) {
            expect(p, ',');
            Node *probability = convert_assign(ty_double, assign_expr(p), t);
            Constant c;
            if (!evaluate(probability, &c) || c.sym || !(c.f >= 0 && c.f <= 1))
                error_tok(t, "expected a constant probability in [0, 1]");
        }
        return comma(effect(NULL, hint, t), e, t);
    }
    if (!strcmp(name, "unreachable") || !strcmp(name, "trap"))
        return intrinsic(BI_TRAP, ty_void, NULL, t);
    if (!strcmp(name, "types_compatible_p")) {
        Type *a = type_name_at(p);
        expect(p, ',');
        Type *b = type_name_at(p);
        /* Outer array qualifiers live on their element type. Preserve
           qualifiers nested behind a pointer, as ordinary compatible does. */
        while (a->kind == TY_ARRAY && b->kind == TY_ARRAY) {
            if (a->len >= 0 && b->len >= 0 && a->len != b->len)
                return num(0, ty_int, t);
            a = a->base;
            b = b->base;
        }
        return num(compatible(a, b), ty_int, t);
    }
    if (!strcmp(name, "isdigit")) {
        Node *arg = convert_assign(ty_int, assign_expr(p), t);
        Node *digit = binary(N_SUB, cast(arg, ty_uint), num('0', ty_uint, t), t);
        return binary(N_LE, digit, num(9, ty_uint, t), t);
    }
    if (!strcmp(name, "choose_expr")) {
        bool test = const_truth(p);
        expect(p, ',');
        Node *a = assign_expr(p);
        expect(p, ',');
        Node *b = assign_expr(p);
        return test ? a : b;
    }
    if (!strcmp(name, "complex")) {
        Node *real = assign_expr(p);
        expect(p, ',');
        Node *imag = assign_expr(p);
        return complex_pair(real, imag, t);
    }
    if (*name == 'c') {
        /* Function arguments undergo conversion even when the original
           expression is an lvalue. The component results are values. */
        Type *part = float_suffix(name, "creal");
        if (part) return complex_part(cast(assign_expr(p), complex_of(part)), false, t);
        part = float_suffix(name, "cimag");
        if (part) return complex_part(cast(assign_expr(p), complex_of(part)), true, t);
        part = float_suffix(name, "conj");
        if (part) return unary(N_BITNOT, cast(assign_expr(p), complex_of(part)), t);
    }

    Type *ty = float_suffix(name, "nan");
    if (ty) return special_float(p, t, ty, true);
    ty = float_suffix(name, "inf");
    if (!ty) ty = float_suffix(name, "huge_val");
    if (ty) return special_float(p, t, ty, false);
    ty = float_suffix(name, "fabs");
    if (!ty) ty = float_suffix(name, "sqrt");
    if (ty) {
        Node *arg = assign_expr(p);
        if (is_complex(arg->ty))
            error_tok(arg->tok, "'%s' requires a real argument", spelling(t));
        return intrinsic(*name == 'f' ? BI_FABS : BI_SQRT, ty, convert_assign(ty, arg, t), t);
    }
    if (float_suffix(name, "isnan"))    return intrinsic(BI_ISNAN, ty_int, fp_input(p), t);
    if (float_suffix(name, "isinf"))    return intrinsic(BI_ISINF, ty_int, fp_input(p), t);
    if (float_suffix(name, "isfinite")) return intrinsic(BI_ISFINITE, ty_int, fp_input(p), t);
    if (float_suffix(name, "signbit"))  return intrinsic(BI_SIGNBIT, ty_int, fp_input(p), t);
    if (!strcmp(name, "isnormal"))       return classify(p, t, true);
    if (!strcmp(name, "fpclassify"))     return classify(p, t, false);
    if (!strcmp(name, "isless"))         return fp_compare(p, t, N_LT);
    if (!strcmp(name, "islessequal"))    return fp_compare(p, t, N_LE);
    if (!strcmp(name, "isgreater"))      return fp_compare(p, t, N_GT);
    if (!strcmp(name, "isgreaterequal")) return fp_compare(p, t, N_GE);
    if (!strcmp(name, "islessgreater"))  return fp_compare(p, t, N_LOR);
    if (!strcmp(name, "isunordered"))    return fp_compare(p, t, N_BITOR);

    static const struct { const char *name; Builtin op; Type **arg; } bits[] = {
        {"bswap16", BI_BSWAP, &ty_ushort}, {"bswap32", BI_BSWAP, &ty_uint},
        {"bswap64", BI_BSWAP, &ty_ulong},
        {"clz", BI_CLZ, &ty_uint}, {"clzl", BI_CLZ, &ty_ulong}, {"clzll", BI_CLZ, &ty_ullong},
        {"ctz", BI_CTZ, &ty_uint}, {"ctzl", BI_CTZ, &ty_ulong}, {"ctzll", BI_CTZ, &ty_ullong},
        {"ffs", BI_FFS, &ty_int}, {"ffsl", BI_FFS, &ty_long}, {"ffsll", BI_FFS, &ty_llong},
        {"popcount", BI_POPCOUNT, &ty_uint}, {"popcountl", BI_POPCOUNT, &ty_ulong},
        {"popcountll", BI_POPCOUNT, &ty_ullong}
    };
    for (size_t i = 0; i < COUNT(bits); i++) {
        if (!strcmp(name, bits[i].name)) {
            Type *arg = *bits[i].arg;
            if (ilp32() && bits[i].op == BI_BSWAP && arg == ty_ulong)
                arg = ty_ullong; /* target uint64_t */
            Type *result = bits[i].op == BI_BSWAP ? arg : ty_int;
            return intrinsic(bits[i].op, result, convert_assign(arg, assign_expr(p), t), t);
        }
    }
    return gnu_builtin(p, t, name);
}

/* Library builtins keep the same call ABI as their hosted or standalone
   definitions. Capital pointer codes have a const-qualified target. */
static Type *signature_type(char code) {
    switch (code) {
    case 'v': return ty_void;
    case 'i': return ty_int;
    case 'l': return ty_long;
    case 'q': return ty_llong;
    case 'z': return size_type();
    case 'p': return pointer_to(ty_void);
    case 's': return pointer_to(ty_char);
    case 'P': case 'S': {
        Type *target = copy_type(code == 'P' ? ty_void : ty_char);
        target->is_const = true;
        return pointer_to(target);
    }
    default: fatal("unknown library builtin type");
    }
}

static Node *library_call(Parser *p, Token *t, const char *name) {
    /* First letter is the result type and '*' marks a variadic tail. */
    static const struct { const char *name, *signature; } functions[] = {
        {"memcpy", "ppPz"}, {"memmove", "ppPz"}, {"memset", "ppiz"},
        {"memcmp", "iPPz"}, {"memchr", "pPiz"}, {"strlen", "zS"},
        {"strcmp", "iSS"},  {"strncmp", "iSSz"}, {"strcpy", "ssS"},
        {"strncpy", "ssSz"}, {"strcat", "ssS"}, {"strncat", "ssSz"},
        {"strchr", "sSi"}, {"strrchr", "sSi"}, {"strstr", "sSS"},
        {"malloc", "pz"}, {"calloc", "pzz"}, {"realloc", "ppz"}, {"free", "vp"},
        {"abs", "ii"}, {"labs", "ll"}, {"llabs", "qq"}, {"abort", "v"}, {"exit", "vi"},
        {"puts", "iS"}, {"putchar", "ii"}, {"printf", "iS*"},
        {"sprintf", "isS*"}, {"snprintf", "iszS*"}
    };
    size_t i;
    for (i = 0; i < COUNT(functions); i++)
        if (!strcmp(name, functions[i].name))
            break;
    if (i == COUNT(functions))
        return NULL;

    if (!strcmp(name, "strlen") && t[2].kind == TK_STR) {
        StringLit str;
        Token *end = decode_string(t + 2, &str);
        if (str.width == 1 && end->kind == ')') {
            p->tok = end + 1;
            return num((int64_t)strlen((char *)str.data), size_type(), t);
        }
    }

    const char *sig = functions[i].signature;
    Type *fn = function_of(signature_type(*sig++));
    Param **tail = &fn->params;
    for (; *sig && *sig != '*'; sig++) {
        *tail = NEW(Param);
        (*tail)->ty = signature_type(*sig);
        tail = &(*tail)->next;
    }
    fn->variadic = *sig == '*';
    Token *id = NEW(Token);
    *id = *t;
    id->text += 10; /* __builtin_ */
    id->len -= 10;
    /* Avoid making the ordinary library name visible in the user's scope. */
    enter_scope(p);
    Var *v = declare_extern(p, id, fn);
    leave_scope(p);
    p->tok = t + 1;
    return parse_call(p, ref_var(v, t));
}

Node *builtin_expr(Parser *p) {
    Token *t = p->tok;
    if (t[1].kind != '(' || t->len < 10)
        return NULL;
    const char *name = spelling(t);
    p->tok += 2;
    Node *e = NULL;
    if (!strncmp(name, "__builtin_", 10)) {
        e = builtin_call(p, t, name + 10);
        if (!e) {
            p->tok = t;
            return library_call(p, t, name + 10);
        }
    } else if (!strncmp(name, "__atomic_", 9))
        e = atomic_expr(p, t, name + 9, false);
    else if (!strncmp(name, "__c11_atomic_", 13))
        e = atomic_expr(p, t, name + 13, true);
    if (!e) {
        p->tok = t;
        return NULL;
    }
    expect(p, ')');
    return e;
}
