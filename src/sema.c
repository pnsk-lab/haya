#include "parse.h"

/* All arithmetic conversions are explicit in the tree. Keep an assignment
   target intact until the backend has evaluated its address exactly once. */

Node *node(NodeKind kind, Type *ty, Token *where) {
    Node *n;
    if (kind == N_COND || (kind >= N_IF && kind <= N_SWITCH)) {
        n = alloc(sizeof(Node) + sizeof(Control));
        n->ctrl = (Control *)(n + 1);
    } else if (kind == N_CASE) {
        n = alloc(sizeof(Node) + sizeof(Case));
        n->arm = (Case *)(n + 1);
    } else {
        n = NEW(Node);
    }
    n->kind = kind;
    n->ty = ty;
    n->tok = where;
    return n;
}

static Node *op_node(NodeKind kind, Type *ty, Node *a, Node *b, Token *where) {
    Node *n = node(kind, ty, where);
    n->lhs = a;
    n->rhs = b;
    return n;
}

Node *num(int64_t value, Type *ty, Token *where) {
    Node *n = node(N_INT, ty, where);
    if (ty->kind == TY_BOOL)
        value = value != 0;
    else if (ty->size == 1)
        value = ty->is_unsigned ? (uint8_t)value : (int8_t)value;
    else if (ty->size == 2)
        value = ty->is_unsigned ? (uint16_t)value : (int16_t)value;
    else if (ty->size == 4)
        value = ty->is_unsigned ? (int64_t)(uint32_t)value : (int32_t)value;
    n->val = value;
    if (int128(ty) && value < 0)
        n->hi = UINT64_MAX;
    return n;
}

Node *real_num(long double value, Type *ty, Token *where) {
    Node *n = node(N_FLOAT, ty, where);
    if (ty->kind == TY_FLOAT)
        value = (float)value;
    else if (ty->kind == TY_DOUBLE)
        value = (double)value;
    n->fval = value;
    return n;
}

Node *ref_var(Var *v, Token *where) {
    Node *n = node(N_VAR, v->ty, where);
    n->var = v;
    v->used = true;
    return n;
}

bool lvalue(Node *expr) {
    while (expr->kind == N_MEMBER)
        expr = expr->lhs;
    return expr->ty->kind != TY_FUNC && expr->ty->kind != TY_VOID &&
           (expr->kind == N_VAR || expr->kind == N_DEREF || expr->kind == N_COMPOUND);
}

static void mark_address(Node *expr, Token *where) {
    while (expr->kind == N_MEMBER)
        expr = expr->lhs;
    if (expr->kind == N_COMPOUND)
        expr = expr->rhs;
    if (expr->kind == N_VAR) {
        if (expr->var->is_register)
            error_tok(where, "cannot take the address of register object '%s'", expr->var->name);
        expr->var->address_taken = true;
    }
}

/* Updates produce the value stored in the field. Keep its width for
   integer promotions, e.g. (u.three_bits = 1) - 2 is a signed int. */
static Field *result_field(Node *n) {
    while (n->kind == N_COMMA)
        n = n->rhs;
    if (n->kind == N_ASSIGN || n->kind == N_UPDATE)
        n = n->lhs;
    return n->kind == N_MEMBER && n->field->bitfield ? n->field : NULL;
}

static bool gnu_mode(void) {
    return !opt.std || !strncmp(opt.std, "gnu", 3);
}

/* Implicit conversions can elide a load-preserving identity conversion. */
static bool same_type(Type *a, Type *b) {
    return a == b || (a->kind == TY_PTR && b->kind == TY_PTR && a->base == b->base &&
                      a->is_const == b->is_const && a->is_volatile == b->is_volatile &&
                      a->is_restrict == b->is_restrict && a->is_atomic == b->is_atomic);
}

static Node *convert(Node *expr, Type *to) {
    if (same_type(expr->ty, to))
        return expr;
    /* GNU i386 extends a pointer as a signed address-sized integer when
       converting directly to a wider integer (even an unsigned one). */
    if (ilp32() && expr->ty->kind == TY_PTR && integer(to) && to->size > 4)
        expr = op_node(N_CAST, ty_int, expr, NULL, expr->tok);
    if (expr->kind == N_INT && integer(expr->ty) && integer(to)) {
        if (to->kind == TY_BOOL && int128(expr->ty))
            return num(expr->val || expr->hi, to, expr->tok);
        Node *n = num(expr->val, to, expr->tok);
        /* A narrow unsigned operand with bit 63 set still widens with
           zero bits. A same-width cast preserves both words verbatim. */
        if (int128(to)) {
            if (int128(expr->ty))
                n->hi = expr->hi;
            else if (expr->ty->is_unsigned)
                n->hi = 0;
        }
        return n;
    }
    return op_node(N_CAST, to, expr, NULL, expr->tok);
}

Node *decay(Node *expr) {
    if (expr->ty->kind == TY_ARRAY)
        mark_address(expr, expr->tok);
    else if (expr->ty->size < 0 && expr->ty->kind != TY_VOID && expr->ty->kind != TY_FUNC)
        error_tok(expr->tok, "value of incomplete type '%s'", type_name(expr->ty));
    return convert(expr, decayed(expr->ty));
}

Node *cast(Node *expr, Type *ty) {
    expr = decay(expr);
    ty = unqualified(ty);
    Type *from = expr->ty;
    if (ty->kind != TY_VOID) {
        bool valid = scalar(from) && scalar(ty) &&
                     !(from->kind == TY_PTR && (floating(ty) || is_complex(ty))) &&
                     !(ty->kind == TY_PTR && (floating(from) || is_complex(from)));
        if (!valid && !(gnu_mode() && aggregate(ty) && compatible(ty, from)))
            error_tok(expr->tok, "invalid cast from '%s' to '%s'", type_name(from), type_name(ty));
    }
    /* Even an identity cast turns an lvalue into a value. */
    if (same_type(from, ty) && (lvalue(expr) || result_field(expr) || expr->kind == N_FLOAT))
        return op_node(N_CAST, ty, expr, NULL, expr->tok);
    return convert(expr, ty);
}

Node *truth(Node *expr) {
    expr = decay(expr);
    if (!scalar(expr->ty))
        error_tok(expr->tok, "expected scalar expression, got '%s'", type_name(expr->ty));
    return is_complex(expr->ty) || int128(expr->ty) ? convert(expr, ty_bool) : expr;
}

/* A narrow unsigned bit-field can promote to signed int. Inspect its width
   before any lvalue conversion has hidden the field behind a cast. */
static Type *promoted_type(Node *expr) {
    Field *f = result_field(expr);
    /* A full-width i386 long retains its rank even though int is also
       32 bits. It is not a narrow bit-field subject to promotion. */
    if (f && ilp32() && f->bit_width == 32 &&
        (expr->ty->kind == TY_LONG || expr->ty->kind == TY_ULONG))
        return promote(expr->ty);
    if (f && f->bit_width <= 32)
        return expr->ty->is_unsigned && f->bit_width == 32 ? ty_uint : ty_int;
    return promote(expr->ty);
}

static Node *operand(Node *expr) {
    if (result_field(expr))
        return convert(expr, promoted_type(expr));
    return decay(expr);
}

Node *unary(NodeKind kind, Node *expr, Token *where) {
    if (kind == N_ADDR) {
        if (result_field(expr))
            error_tok(where, "cannot take the address of a bit-field");
        /* GNU linker symbols can be declared as extern const void.
           Taking the address does not read an object of void type. */
        bool linker_name = expr->ty->kind == TY_VOID && expr->kind == N_VAR &&
                           expr->var->sym && gnu_mode();
        if (!linker_name && expr->kind != N_DEREF && expr->ty->kind != TY_FUNC && !lvalue(expr))
            error_tok(where, "address-of requires an lvalue or a function");
        mark_address(expr, where);
        return op_node(kind, pointer_to(expr->ty), expr, NULL, where);
    }
    if (kind == N_NOT)
        return op_node(kind, ty_int, truth(expr), NULL, where);

    expr = operand(expr);
    if (kind == N_DEREF) {
        if (expr->ty->kind != TY_PTR)
            error_tok(where, "cannot dereference '%s'", type_name(expr->ty));
        return op_node(kind, expr->ty->base, expr, NULL, where);
    }
    if (kind == N_BITNOT && !integer(expr->ty) && !is_complex(expr->ty))
        error_tok(where, "bitwise complement requires an integer");
    if (!arithmetic(expr->ty))
        error_tok(where, "unary arithmetic requires an arithmetic operand");
    Type *ty = promote(expr->ty);
    if (kind == N_ADD)
        return cast(expr, ty);
    return op_node(kind, ty, convert(expr, ty), NULL, where);
}

/* Const/volatile qualification of a record applies to its member, or to
   the elements if that member is an array. Never mutate the field type. */
static Type *qualify_member(Type *ty, Type *record) {
    if (!record->is_const && !record->is_volatile)
        return ty;
    Type *out = copy_type(ty);
    if (ty->kind == TY_ARRAY)
        out->base = qualify_member(ty->base, record);
    else {
        out->is_const |= record->is_const;
        out->is_volatile |= record->is_volatile;
    }
    return out;
}

Node *member(Node *base, Field *field, Token *where) {
    Type *ty = field->ty;
    /* Preserve the declared type for layout. Use the field's integer
       mode when a narrower, exact-width i386 value is read. */
    int w = field->bit_width;
    bool narrow_mode = field->bitfield && ilp32() && w < ty->size * 8 &&
                       (w == 8 || w == 16 || w == 32);
    if (field->bitfield && (int128(ty) || narrow_mode)) {
        bool u = ty->is_unsigned;
        Type *storage = w <= 8 ? (u ? ty_uchar : ty_schar) :
                        w <= 16 ? (u ? ty_ushort : ty_short) :
                        w <= 32 ? (u ? ty_uint : ty_int) : (u ? ty_ulong : ty_long);
        ty = qualify_member(storage, ty);
    }
    ty = qualify_member(ty, base->ty);
    Node *n = op_node(N_MEMBER, ty, base, NULL, where);
    n->field = field;
    return n;
}

Node *size_expr(Type *ty, Token *where) {
    Type *sz = size_type();
    if (ty->kind == TY_VOID || ty->kind == TY_FUNC) {
        if (gnu_mode())
            return num(1, sz, where);
        error_tok(where, "invalid size of '%s'", type_name(ty));
    }
    if (ty->size < 0)
        error_tok(where, "size of incomplete type '%s'", type_name(ty));
    if (ty->kind == TY_ARRAY && variably_sized(ty)) {
        if (ty->vla_size)
            return ref_var(ty->vla_size, where);
        Node *count = ty->vla_len;
        if (!count && ty->len < 0)
            error_tok(where, "array length not known in this context");
        if (!count)
            count = num(ty->len, sz, where);
        return binary(N_MUL, convert(count, sz), size_expr(ty->base, where), where);
    }
    return num(ty->size, sz, where);
}

static Node *stride(Type *ptr, Token *where) {
    if (ptr->base->size > 0)
        return num(ptr->base->size, ptrdiff_type(), where);
    return convert(size_expr(ptr->base, where), ptrdiff_type());
}

static Node *scale_index(Type *ptr, Node *index, Token *where) {
    if (!integer(index->ty))
        error_tok(where, "pointer arithmetic requires an integer offset");
    /* Most subscripts have a fixed stride. Avoid allocating temporary
       cast, size and product nodes to represent one displacement. */
    int64_t size = ptr->base->size;
    Type *diff = ptrdiff_type();
    if (size == 1)
        return convert(index, diff);
    if (size > 0 && index->kind == N_INT) {
        uint64_t offset = (uint64_t)size * (uint64_t)index->val;
        return num((int64_t)offset, diff, where);
    }
    return op_node(N_MUL, diff, convert(index, diff), stride(ptr, where), where);
}

static Node *ptrdiff(Node *a, Node *b, Token *where) {
    if (!compatible(a->ty->base, b->ty->base))
        error_tok(where, "subtraction of incompatible pointer types '%s' and '%s'",
                  type_name(a->ty), type_name(b->ty));
    Node *unit = stride(a->ty, where);
    Node *bytes = op_node(N_SUB, ptrdiff_type(), a, b, where);
    if (unit->kind == N_INT && unit->val == 1)
        return bytes;
    if (unit->kind == N_INT && unit->val == 0)
        error_tok(where, "subtraction of pointers to a zero-size type");
    return op_node(N_DIV, ptrdiff_type(), bytes, unit, where);
}

/* Both x op y and x op= y use these conversions. For op= only the value
   read from x is converted to the calculation type, never its address. */
static Type *calculation(NodeKind kind, Node *a, Node **b, Token *where) {
    if ((kind == N_ADD || kind == N_SUB) && a->ty->kind == TY_PTR) {
        *b = scale_index(a->ty, *b, where);
        return unqualified(a->ty);
    }
    Type *ta = a->ty;
    Type *tb = (*b)->ty;
    if (!arithmetic(ta) || !arithmetic(tb))
        error_tok(where, "invalid operands '%s' and '%s'", type_name(ta), type_name(tb));
    if ((kind == N_MOD || kind == N_BITAND || kind == N_BITXOR || kind == N_BITOR ||
         kind == N_SHL || kind == N_SHR) && (!integer(ta) || !integer(tb)))
        error_tok(where, "operator requires two integers");
    if (kind == N_SHL || kind == N_SHR) {
        Type *left = promoted_type(a);
        /* A narrow shift consumes the count in a register. Every defined
           count fits in it, regardless of the original count's width. */
        *b = convert(*b, int128(tb) && !int128(left) ? ty_ulong : promote(tb));
        return left;
    }
    Type *ty = common_type(promoted_type(a), tb);
    *b = convert(*b, ty);
    return ty;
}

/* Integer constant zero and its cast to void * are both null pointer
   constants. In particular, a null void * variable is not one. */
static bool null_pointer(Node *expr) {
    if (expr->kind == N_CAST && expr->ty->kind == TY_PTR) {
        Type *p = expr->ty->base;
        if (p->kind != TY_VOID || p->is_const || p->is_volatile)
            return false;
        expr = expr->lhs;
    }
    if (!integer(expr->ty))
        return false;
    if (expr->kind == N_INT)
        return expr->val == 0 && (!int128(expr->ty) || !expr->hi);
    Constant value;
    return integer_constant(expr, &value) && value.i == 0 && (!int128(expr->ty) || !value.hi);
}

static bool compatible_targets(Type *a, Type *b) {
    if (a->kind == TY_VOID || b->kind == TY_VOID)
        return gnu_mode() || (a->kind != TY_FUNC && b->kind != TY_FUNC);
    return compatible(a, b);
}

static Node *comparison(NodeKind kind, Node *a, Node *b, Token *where) {
    if (arithmetic(a->ty) && arithmetic(b->ty)) {
        Type *ty = common_type(a->ty, b->ty);
        if (is_complex(ty) && kind != N_EQ && kind != N_NE)
            error_tok(where, "ordered comparison of complex values");
        a = convert(a, ty);
        b = convert(b, ty);
    } else if (a->ty->kind == TY_PTR && b->ty->kind == TY_PTR) {
        Type *left = a->ty->base;
        Type *right = b->ty->base;
        if (!compatible_targets(left, right) && !null_pointer(a) && !null_pointer(b))
            warn_tok(where, "comparison of distinct pointer types '%s' and '%s'",
                     type_name(a->ty), type_name(b->ty));
        if (kind != N_EQ && kind != N_NE && !gnu_mode() &&
            (left->kind == TY_FUNC || right->kind == TY_FUNC || !compatible(left, right)))
            error_tok(where, "ordered comparison requires pointers to compatible object types");
        b = convert(b, a->ty);
    } else if ((kind == N_EQ || kind == N_NE) && a->ty->kind == TY_PTR && null_pointer(b)) {
        b = convert(b, a->ty);
    } else if ((kind == N_EQ || kind == N_NE) && b->ty->kind == TY_PTR && null_pointer(a)) {
        a = convert(a, b->ty);
    } else {
        error_tok(where, "cannot compare '%s' and '%s'", type_name(a->ty), type_name(b->ty));
    }
    return op_node(kind, ty_int, a, b, where);
}

Node *binary(NodeKind kind, Node *a, Node *b, Token *where) {
    if (kind == N_COMMA)
        return comma(a, b, where);
    if (kind == N_LAND || kind == N_LOR)
        return op_node(kind, ty_int, truth(a), truth(b), where);
    a = operand(a);
    b = operand(b);
    if (kind >= N_EQ && kind <= N_GE)
        return comparison(kind, a, b, where);
    if (kind == N_SUB && a->ty->kind == TY_PTR && b->ty->kind == TY_PTR)
        return ptrdiff(a, b, where);
    if (kind == N_ADD && b->ty->kind == TY_PTR) {
        Node *tmp = a;
        a = b;
        b = tmp;
    }
    Type *ty = calculation(kind, a, &b, where);
    return op_node(kind, ty, convert(a, ty), b, where);
}

static bool contains_const(Type *ty) {
    if (ty->is_const)
        return true;
    if (ty->kind == TY_ARRAY)
        return contains_const(ty->base);
    if (aggregate(ty))
        for (Field *f = ty->fields; f; f = f->next)
            if (contains_const(f->ty))
                return true;
    return false;
}

static void check_target(Node *lhs, Token *where, bool init) {
    if (!lvalue(lhs))
        error_tok(where, "assignment requires a modifiable lvalue");
    if (lhs->ty->kind == TY_ARRAY)
        error_tok(where, "cannot assign to an array");
    if (lhs->ty->size < 0)
        error_tok(where, "assignment to incomplete type '%s'", type_name(lhs->ty));
    if (lhs->ty->is_atomic && lhs->ty->size > 8)
        error_tok(where, "atomic types wider than 64 bits are not supported");
    if (!init && contains_const(lhs->ty))
        error_tok(where, "assignment to a read-only object");
}

static bool drops_qualifiers(Type *dst, Type *src) {
    return (src->is_const && !dst->is_const) || (src->is_volatile && !dst->is_volatile) ||
           (src->is_atomic && !dst->is_atomic) || (src->is_restrict && !dst->is_restrict);
}

/* Only the immediate pointees can differ in signedness. Match by rank,
   not size (long and long long have equal size on x86-64). Plain char
   belongs with both signed and unsigned char even under -funsigned-char. */
static bool pointer_sign_difference(Type *dst, Type *src) {
    TypeKind a = dst->kind, b = src->kind;
    if (dst->is_atomic != src->is_atomic || a == b)
        return false;
    if (a >= TY_CHAR && a <= TY_UCHAR)
        return b >= TY_CHAR && b <= TY_UCHAR;
    /* Signed and unsigned kinds form consecutive pairs starting at short. */
    return a >= TY_SHORT && a <= TY_U128 && b >= TY_SHORT && b <= TY_U128 &&
           (a - TY_SHORT) / 2 == (b - TY_SHORT) / 2;
}

Node *convert_assign(Type *ty, Node *expr, Token *where) {
    expr = decay(expr);
    ty = unqualified(ty);
    Type *from = expr->ty;
    if (same_type(ty, from) && ty->kind != TY_VOID)
        return expr;
    if (arithmetic(ty) && arithmetic(from))
        return convert(expr, ty);
    if (ty->kind == TY_BOOL && from->kind == TY_PTR)
        return convert(expr, ty);
    if (aggregate(ty) && compatible(ty, from))
        return convert(expr, ty);
    if (ty->kind == TY_PTR) {
        if (null_pointer(expr))
            return convert(expr, ty);
        if (from->kind == TY_PTR) {
            Type *dst = ty->base;
            Type *src = from->base;
            bool drops = drops_qualifiers(dst, src);
            if (!compatible_targets(dst, src)) {
                if (pointer_sign_difference(dst, src)) {
                    /* A dropped qualifier is a stronger diagnostic. */
                    if (!drops && !opt.no_pointer_sign)
                        warn_tok(where, "pointer targets differ in signedness, "
                                        "converting '%s' to '%s' [-Wpointer-sign]",
                                 type_name(from), type_name(ty));
                } else {
                    warn_tok(where, "incompatible pointer types, converting '%s' to '%s'",
                             type_name(from), type_name(ty));
                }
            }
            if (drops)
                warn_tok(where, "pointer conversion from '%s' to '%s' discards qualifiers",
                         type_name(from), type_name(ty));
            return convert(expr, ty);
        }
    }
    error_tok(where, "cannot implicitly convert '%s' to '%s'", type_name(from), type_name(ty));
}

/* GNU transparent unions admit a member value only at a call boundary.
   Prefer a type match, then a pointer conversion that keeps qualifiers. */
static Field *argument_field(Type *ty, Node *expr) {
    Field *match = NULL, *lossy = NULL;
    bool null = null_pointer(expr);
    for (Field *f = ty->fields; f; f = f->next) {
        if (compatible(f->ty, expr->ty))
            return f;
        if (f->ty->kind != TY_PTR)
            continue;
        if (null)
            match = f;
        else if (expr->ty->kind == TY_PTR && compatible_targets(f->ty->base, expr->ty->base)) {
            if (drops_qualifiers(f->ty->base, expr->ty->base))
                lossy = f;
            else
                match = f;
        }
    }
    return match ? match : lossy;
}

/* Keep one typed store in a compound literal. This preserves single
   evaluation and gives the ABI and inline expansion a real union value.
   At file scope the static initializer consumes the store directly. */
static Node *union_value(Parser *p, Type *ty, Field *f, Node *expr, Token *where) {
    ty = unqualified(ty);
    Var *tmp = p->fn ? local_var(p, NULL, ty) : NEW(Var);
    tmp->ty = ty;
    tmp->align = ty->align;
    tmp->tok = where;
    Node *target = member(ref_var(tmp, where), f, where);
    Node *init = assignment(target, expr, where, true);
    return op_node(N_COMPOUND, ty, init, ref_var(tmp, where), where);
}

Node *convert_argument(Parser *p, Type *ty, Node *expr, Token *where) {
    if (ty->kind != TY_UNION || !ty->transparent || compatible(ty, expr->ty))
        return convert_assign(ty, expr, where);
    expr = decay(expr);
    Field *field = argument_field(ty, expr);
    if (!field)
        error_tok(where, "no member of transparent union '%s' matches '%s'",
                  type_name(ty), type_name(expr->ty));
    return union_value(p, ty, field, expr, where);
}

Node *union_cast(Parser *p, Type *ty, Node *expr, Token *where) {
    if (!gnu_mode() || compatible(ty, expr->ty))
        return cast(expr, ty);
    expr = decay(expr);
    for (Field *f = ty->fields; f; f = f->next) {
        if (compatible(f->ty, expr->ty)) {
            Node *value = union_value(p, ty, f, expr, where);
            /* The cast result itself cannot be assigned to or addressed. */
            return op_node(N_CAST, value->ty, value, NULL, where);
        }
    }
    error_tok(where, "cast to '%s' from non-member type '%s'",
              type_name(ty), type_name(expr->ty));
}

Node *assignment(Node *lhs, Node *rhs, Token *where, bool init) {
    check_target(lhs, where, init);
    if (lhs->kind == N_VAR && lhs->var->is_param)
        lhs->var->param_assigned = true;
    Type *ty = unqualified(lhs->ty);
    return op_node(N_ASSIGN, ty, lhs, convert_assign(ty, rhs, where), where);
}

Node *update(NodeKind op, Node *lhs, Node *rhs, bool post, Token *where) {
    check_target(lhs, where, false);
    rhs = operand(rhs);
    Type *calc = calculation(op, lhs, &rhs, where);
    if (lhs->ty->is_atomic && int128(calc))
        error_tok(where, "atomic compound assignment requires at most 64-bit integer arithmetic");
    Node *n = op_node(N_UPDATE, unqualified(lhs->ty), lhs, rhs, where);
    n->calc = calc;
    n->post = post;
    n->op = op;
    return n;
}

static Type *pointer_result(Node *a, Node *b, Token *where) {
    if (a->ty->kind == TY_PTR && null_pointer(b))
        return a->ty;
    if (b->ty->kind == TY_PTR && null_pointer(a))
        return b->ty;
    if (a->ty->kind != TY_PTR || b->ty->kind != TY_PTR)
        error_tok(where, "type mismatch in conditional expression");
    Type *left = a->ty->base;
    Type *right = b->ty->base;
    if (left == right)
        return a->ty;
    Type *target = left;
    if (!compatible_targets(left, right)) {
        warn_tok(where, "pointer type mismatch in conditional expression");
        target = ty_void;
    } else if (right->kind == TY_VOID || (left->kind == TY_FUNC && left->oldstyle) ||
               (left->kind == TY_ARRAY && left->len == -1)) {
        target = right;
    }
    target = copy_type(target);
    target->is_const = left->is_const || right->is_const;
    target->is_volatile = left->is_volatile || right->is_volatile;
    target->is_restrict = left->is_restrict || right->is_restrict;
    target->is_atomic = left->is_atomic || right->is_atomic;
    return pointer_to(target);
}

Node *conditional(Node *cond, Node *a, Node *b, Token *where) {
    cond = truth(cond);
    a = operand(a);
    b = operand(b);
    Type *ty;
    if (arithmetic(a->ty) && arithmetic(b->ty))
        ty = common_type(a->ty, b->ty);
    else if (aggregate(a->ty) && compatible(a->ty, b->ty))
        ty = a->ty;
    else if (a->ty->kind == TY_VOID || b->ty->kind == TY_VOID) {
        if (!gnu_mode() && a->ty->kind != b->ty->kind)
            error_tok(where, "only one conditional operand has void type");
        ty = ty_void;
    } else if (a->ty->kind == TY_PTR || b->ty->kind == TY_PTR)
        ty = pointer_result(a, b, where);
    else
        error_tok(where, "type mismatch in conditional expression");
    Node *n = node(N_COND, ty, where);
    n->ctrl->cond = cond;
    n->ctrl->then = convert(a, ty);
    n->ctrl->els = convert(b, ty);
    return n;
}

Node *comma(Node *a, Node *b, Token *where) {
    if (!a || !b)
        return a ? a : b;
    if (result_field(b))
        return op_node(N_COMMA, unqualified(b->ty), decay(a), b, where);
    b = decay(b);
    return op_node(N_COMMA, b->ty, decay(a), b, where);
}
