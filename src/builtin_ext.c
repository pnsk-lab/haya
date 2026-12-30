#include "parse.h"

static Token *builtin_name(const char *name) {
    Token *t = NEW(Token);
    t->kind = TK_ID;
    t->text = name;
    t->len = (int)strlen(name);
    return t;
}

/* Bind target types even when the program provides its own stdarg.h.
   SysV i386 uses a char pointer, AMD64 uses a one-element record array. */
void bind_builtin_types(Parser *p) {
    if (ilp32()) {
        bind_name(p, builtin_name("__builtin_va_list"))->alias = pointer_to(ty_char);
        return;
    }
    bind_name(p, builtin_name("__int128_t"))->alias = ty_i128;
    bind_name(p, builtin_name("__uint128_t"))->alias = ty_u128;
    Type *cursor = copy_type(pointer_to(ty_char));
    cursor->ms_cursor = true;
    bind_name(p, builtin_name("__builtin_ms_va_list"))->alias = cursor;
    static const char *names[] = {
        "gp_offset", "fp_offset", "overflow_arg_area", "reg_save_area"
    };
    Type *state = new_type(TY_STRUCT, -1, 1);
    state->tag = builtin_name("__haya_va_tag");
    Field **tail = &state->fields;
    for (size_t i = 0; i < COUNT(names); i++) {
        Field *field = NEW(Field);
        field->name = builtin_name(names[i]);
        field->ty = i < 2 ? ty_uint : pointer_to(ty_void);
        *tail = field;
        tail = &field->next;
    }
    layout_record(state, 0, 0, state->tag);
    bind_tag(p, state->tag, state);
    bind_name(p, builtin_name("__builtin_va_list"))->alias = array_of(state, 1);
}

/* GNU checked arithmetic uses an unbounded signed intermediate even for
   mixed signed/unsigned operands. Compare magnitudes to the destination
   range before adding or multiplying, so even UINT64_MAX squared needs
   no wider host type and never executes a signed overflowing operation. */
static bool overflow_predicate(Node *n, int64_t *value) {
    Node *a = n->lhs;
    Node *b = a->next;
    Node *result = b->next;
    Constant ca, cb;
    if (!evaluate(a, &ca) || ca.sym || !evaluate(b, &cb) || cb.sym)
        return false;
    bool xneg = !a->ty->is_unsigned && ca.i < 0;
    bool yneg = !b->ty->is_unsigned && cb.i < 0;
    uint64_t x = xneg ? -(uint64_t)ca.i : (uint64_t)ca.i;
    uint64_t y = yneg ? -(uint64_t)cb.i : (uint64_t)cb.i;
    if (n->op == N_SUB && y)
        yneg = !yneg;
    bool negative;
    if (n->op == N_MUL) {
        negative = x && y && xneg != yneg;
    } else if (xneg != yneg) {
        negative = x > y ? xneg : y > x && yneg;
        x = x > y ? x - y : y - x;
        y = 0;
    } else {
        negative = xneg;
    }

    int width = (int)result->val;
    uint64_t limit;
    if (result->ty->is_unsigned) {
        if (negative) {
            *value = 1;
            return true;
        }
        limit = UINT64_MAX >> (64 - width);
    } else {
        limit = (1ULL << (width - 1)) - !negative;
    }
    *value = n->op == N_MUL ? y && x > limit / y : x > limit || y > limit - x;
    return true;
}

/* Operations such as an address-of or a nonvolatile field access are
   harmless on their own, but their address computations may have effects.
   The third argument of an overflow predicate only contributes effects.
   Object-size queries must never evaluate their pointer argument. */
static bool effects(Node *n, bool read) {
    if (!n) return false;
    if (read && (n->ty->is_volatile || n->ty->is_atomic) &&
        n->ty->kind != TY_ARRAY && lvalue(n))
        return true;
    switch (n->kind) {
    case N_NOP: case N_INT: case N_FLOAT: case N_VAR:
        return false;
    case N_ADDR: case N_MEMBER:
        return effects(n->lhs, false);
    case N_DEREF: case N_CAST: case N_NEG: case N_BITNOT: case N_NOT:
        return effects(n->lhs, true);
    case N_COND:
        return effects(n->ctrl->cond, true) || effects(n->ctrl->then, read) ||
               effects(n->ctrl->els, read);
    case N_BUILTIN:
        if (n->builtin == BI_CONSTANT_P || n->builtin == BI_OBJECT_SIZE)
            return false;
        if (n->builtin <= BI_POPCOUNT)
            return effects(n->lhs, true);
        return true;
    default:
        if ((n->kind >= N_ADD && n->kind <= N_LOR) || n->kind == N_COMMA)
            return effects(n->lhs, true) || effects(n->rhs, true);
        return true;
    }
}

static int64_t bytes_left(Type *ty, uint64_t off) {
    if (ty->size < 0 || variably_sized(ty))
        return -1;
    return off <= (uint64_t)ty->size ? ty->size - (int64_t)off : 0;
}

static int64_t pointer_extent(Node *p, int mode, uint64_t off, bool indexed);

/* Track the offset relative to the most recent object boundary. For
   subobject modes, stop at a field. Whole-object modes continue past its
   containing record, including any intervening padding and later fields. */
static int64_t object_extent(Node *n, int mode, uint64_t off) {
    switch (n->kind) {
    case N_VAR: case N_COMPOUND:
        return bytes_left(n->ty, off);
    case N_MEMBER:
        if (mode & 1) {
            /* A trailing array reached through an unknown pointer can be
               a variable-sized tail, even with an old-style [0] or [1]
               declaration. Do not claim a bound in that case. */
            if (n->ty->kind == TY_ARRAY && !n->field->next &&
                n->lhs->ty->kind == TY_STRUCT && object_extent(n->lhs, 0, 0) < 0)
                return -1;
            return bytes_left(n->ty, off);
        }
        return object_extent(n->lhs, mode, off + (uint64_t)n->field->offset);
    case N_DEREF:
        return pointer_extent(n->lhs, mode, off, true);
    default:
        return -1;
    }
}

static int64_t pointer_extent(Node *p, int mode, uint64_t off, bool indexed) {
    for (;;) {
        Constant c;
        if (p->ty->kind == TY_ARRAY) {
            /* The innermost indexed array, including a zero subscript,
               bounds &matrix[row][column] in subobject modes. */
            if ((mode & 1) && indexed && p->kind == N_DEREF)
                return bytes_left(p->ty, off);
            return object_extent(p, mode, off);
        }
        switch (p->kind) {
        case N_CAST:
            if (p->lhs->ty->kind != TY_PTR && p->lhs->ty->kind != TY_ARRAY)
                return -1;
            p = p->lhs;
            break;
        case N_ADDR:
            return object_extent(p->lhs, mode, off);
        case N_ADD: case N_SUB:
            /* Pointer arithmetic was scaled to byte offsets by sema. */
            if (!evaluate(p->rhs, &c) || c.sym)
                return -1;
            off += p->kind == N_ADD ? (uint64_t)c.i : -(uint64_t)c.i;
            p = p->lhs;
            break;
        case N_COMMA:
            p = p->rhs;
            break;
        case N_COND: {
            Control *ctrl = p->ctrl;
            if (evaluate(ctrl->cond, &c) && !c.sym) {
                bool yes = floating(ctrl->cond->ty) ? c.f != 0 : c.i || c.hi;
                p = yes ? ctrl->then : ctrl->els;
                break;
            }
            int64_t a = pointer_extent(ctrl->then, mode, off, indexed);
            int64_t b = pointer_extent(ctrl->els, mode, off, indexed);
            if (a < 0 || b < 0) return -1;
            return mode & 2 ? (a < b ? a : b) : (a > b ? a : b);
        }
        default:
            return -1;
        }
    }
}

/* GNU constant_p recognizes a string literal through pointer conversions.
   Other object addresses are relocation constants, not literal values. */
static bool literal_string(Node *n) {
    while (n->kind == N_CAST && n->ty->kind == TY_PTR)
        n = n->lhs;
    return n->kind == N_VAR && n->tok && n->tok->kind == TK_STR;
}

/* Evaluate during parsing for integer constant expressions, then again
   after inlining so a parameter replaced with a literal or a fixed-size
   array gains its caller's constant value or object extent. */
bool fold_builtin(Node *n, int64_t *value) {
    Node *arg = n->lhs;
    if (n->builtin == BI_OVERFLOW_P)
        return overflow_predicate(n, value);
    if (n->builtin == BI_CONSTANT_P) {
        Constant c;
        *value = literal_string(arg) || (evaluate(arg, &c) && !c.sym);
        return true;
    }
    if (n->builtin == BI_OBJECT_SIZE) {
        int mode = (int)arg->next->val;
        int64_t size = effects(arg, true) ? -1 : pointer_extent(arg, mode, 0, false);
        *value = size < 0 && (mode & 2) ? 0 : size;
        if (ilp32())
            *value = (uint32_t)*value;
        return true;
    }
    return false;
}

static Node *builtin_node(Builtin op, Type *ty, Node *first, Token *t) {
    Node *n = node(N_BUILTIN, ty, t);
    n->builtin = op;
    n->lhs = first;
    return n;
}

static Node *overflow_expr(Parser *p, Token *t, const char *name) {
    /* The fixed-type families have a leading s/u and a width suffix.
       Generic forms preserve each input's original width and signedness. */
    bool fixed = name[0] == 'u' || (name[0] == 's' && name[1] != 'u');
    const char *op = fixed ? name + 1 : name;
    NodeKind operation;
    if (!strncmp(op, "add", 3)) operation = N_ADD;
    else if (!strncmp(op, "sub", 3)) operation = N_SUB;
    else if (!strncmp(op, "mul", 3)) operation = N_MUL;
    else return NULL;
    const char *suffix = op + 3;
    Type *type = NULL;
    if (fixed) {
        bool uns = *name == 'u';
        if (*suffix != 'l') type = uns ? ty_uint : ty_int;
        else if (suffix[1] != 'l') {
            suffix++;
            type = uns ? ty_ulong : ty_long;
        } else {
            suffix += 2;
            type = uns ? ty_ullong : ty_llong;
        }
    }
    bool predicate = !fixed && !strcmp(suffix, "_overflow_p");
    if (!predicate && strcmp(suffix, "_overflow"))
        return NULL;

    Node *a = decay(assign_expr(p));
    expect(p, ',');
    Node *b = decay(assign_expr(p));
    expect(p, ',');
    Node *dest = assign_expr(p);
    if (fixed) {
        a = convert_assign(type, a, t);
        b = convert_assign(type, b, t);
    } else if (!integer(a->ty) || !integer(b->ty)) {
        error_tok(t, "overflow operands must be integers");
    }
    if (!predicate) {
        dest = decay(dest);
        if (dest->ty->kind != TY_PTR || dest->ty->base->is_const)
            error_tok(dest->tok, "overflow result requires a pointer to a writable integer");
    }
    Type *out = predicate ? dest->ty : dest->ty->base;
    if (!integer(out) || out->kind == TY_BOOL || out->kind == TY_ENUM ||
        (!predicate && out->is_atomic))
        error_tok(dest->tok, "invalid overflow result type '%s'", type_name(out));
    if (a->ty->size > 8 || b->ty->size > 8 || out->size > 8)
        error_tok(t, "overflow builtins support integer widths up to 64 bits");
    if (fixed && !compatible(out, type))
        error_tok(dest->tok, "overflow result requires a pointer to '%s'", type_name(type));

    Node *prefix = NULL;
    if (predicate) {
        int bits = (int)out->size * 8;
        if (dest->kind == N_MEMBER && dest->field->bitfield)
            bits = dest->field->bit_width;
        if (effects(dest, true))
            prefix = dest;
        dest = num(bits, unqualified(out), t);
    }
    a->next = b;
    b->next = dest;
    Node *n = builtin_node(predicate ? BI_OVERFLOW_P : BI_OVERFLOW, ty_bool, a, t);
    n->op = operation;
    int64_t value;
    if (predicate && fold_builtin(n, &value))
        n = num(value, ty_bool, t);
    return comma(prefix, n, t);
}

static Node *object_size(Parser *p, Token *t) {
    p->unevaluated++;
    Node *arg = decay(assign_expr(p));
    p->unevaluated--;
    if (arg->ty->kind != TY_PTR)
        arg = convert_assign(pointer_to(ty_void), arg, t);
    expect(p, ',');
    int64_t mode = const_expr(p);
    if (mode < 0 || mode > 3)
        error_tok(t, "object size mode must be in [0, 3]");
    arg->next = num(mode, ty_int, t);
    return builtin_node(BI_OBJECT_SIZE, size_type(), arg, t);
}

static Node *prefetch(Parser *p, Token *t) {
    Node *address = decay(assign_expr(p));
    if (address->ty->kind != TY_PTR)
        address = convert_assign(pointer_to(ty_void), address, t);
    int64_t rw = 0, locality = 3;
    if (eat(p, ',')) {
        rw = const_expr(p);
        if (eat(p, ','))
            locality = const_expr(p);
    }
    if (rw < 0 || rw > 1 || locality < 0 || locality > 3)
        error_tok(t, "invalid prefetch hint (rw must be 0..1 and locality 0..3)");
    address->next = num(rw, ty_int, t);
    address->next->next = num(locality, ty_int, t);
    return builtin_node(BI_PREFETCH, ty_void, address, t);
}

/* The underlying pointer is unchanged. A target may exploit the alignment
   promise, but the arguments must still be evaluated exactly once. */
static Node *aligned_pointer(Parser *p, Token *t) {
    Node *ptr = decay(assign_expr(p));
    if (ptr->ty->kind != TY_PTR)
        ptr = convert_assign(pointer_to(ty_void), ptr, t);
    expect(p, ',');
    Node *align = convert_assign(size_type(), assign_expr(p), t);
    Node *prefix = effects(align, true) ? align : NULL;
    if (eat(p, ',')) {
        Node *offset = convert_assign(ptrdiff_type(), assign_expr(p), t);
        if (effects(offset, true))
            prefix = comma(prefix, offset, t);
    }
    return comma(prefix, cast(ptr, pointer_to(ty_void)), t);
}

Node *gnu_builtin(Parser *p, Token *t, const char *name) {
    if (!strcmp(name, "object_size"))
        return object_size(p, t);
    if (!strcmp(name, "prefetch"))
        return prefetch(p, t);
    if (!strcmp(name, "assume_aligned"))
        return aligned_pointer(p, t);
    if (!strcmp(name, "frame_address") || !strcmp(name, "return_address")) {
        int64_t level = const_expr(p);
        if (level < 0 || level > UINT_MAX)
            error_tok(t, "frame level must be a nonnegative unsigned constant");
        Builtin op = *name == 'f' ? BI_FRAME_ADDRESS : BI_RETURN_ADDRESS;
        return builtin_node(op, pointer_to(ty_void), num(level, ty_uint, t), t);
    }
    if (!strcmp(name, "extract_return_addr") || !strcmp(name, "frob_return_addr"))
        return convert_assign(pointer_to(ty_void), assign_expr(p), t);
    return overflow_expr(p, t, name);
}
