#include "x64.h"

/* The expression result lives in RAX, XMM0, or ST(0). Addresses are the
   representation of aggregate values. Use frame-relative temporary slots
   rather than a push/pop stack so that a nested alloca cannot invalidate
   an operand and call sites stay aligned. */
static void statement(CG *g, Node *n);
static void branch_if(CG *g, Node *n, Jump *target, bool yes);

int slot(CG *g, int size, int align) {
    if (g->used < g->live)
        g->used = g->live;
    if (size < 0 || align <= 0 || size > INT32_MAX - g->used - align)
        error_tok(g->fn->var->tok, "stack frame exceeds implementation limit");
    /* RBP is two words below the alignment boundary, after the return
       address and saved RBP. This also works for every align <= 16. */
    g->used = (int)(align_up((size_t)g->used + size + 16, align) - 16);
    if (g->max_used < g->used)
        g->max_used = g->used;
    if (g->stack_align < align)
        g->stack_align = align;
    return g->used;
}

static void clear_reg(CG *g, int reg) {
    alu(g, X_XOR, reg, reg, false);
}

static void constant(CG *g, int reg, int64_t value) {
    if (value)
        imm(g, reg, value);
    else
        clear_reg(g, reg);
}

void normalize(CG *g, Type *ty) {
    if (ty->kind == TY_BOOL) {
        test_reg(g, RAX, true);
        setcc(g, CC_NE, RAX);
    } else if (ty->size == 1) {
        rr(g, ty->is_unsigned ? 0x0fb6 : 0x0fbe, !ty->is_unsigned, RAX, RAX);
    } else if (ty->size == 2) {
        rr(g, ty->is_unsigned ? 0x0fb7 : 0x0fbf, !ty->is_unsigned, RAX, RAX);
    } else if (ty->size == 4) {
        rr(g, ty->is_unsigned ? 0x89 : 0x63, !ty->is_unsigned, RAX, RAX);
    }
}

void gen_cast(CG *g, Type *from, Type *to) {
    if (from == to)
        return;
    if (int128(from) || int128(to)) {
        if (to->kind != TY_VOID && !(int128(from) && int128(to)))
            wide_cast(g, from, to);
        return;
    }
    if (is_complex(from) || is_complex(to)) {
        cx_cast(g, from, to);
        return;
    }
    if (floating(from) || floating(to)) {
        fp_cast(g, from, to);
        return;
    }
    if (to->kind == TY_VOID || to->kind == TY_PTR || aggregate(to))
        return;
    if (to->kind == TY_BOOL || to->size < from->size ||
        (to->size < 8 && to->is_unsigned != from->is_unsigned))
        normalize(g, to);
}

static void load_value(CG *g, Type *ty, int base, int disp) {
    if (ty->kind == TY_LDOUBLE)
        rm(g, 0xdb, false, 5, base, disp);
    else if (floating(ty))
        xmm_load(g, 0, base, disp, (int)ty->size);
    else if (scalar(ty) && !indirect_value(ty))
        load(g, RAX, base, disp, (int)ty->size, ty->is_unsigned);
    else if (disp || base != RAX)
        lea(g, RAX, base, disp);
}

void gen_load(CG *g, Type *ty) {
    load_value(g, ty, RAX, 0);
}

void gen_store(CG *g, Type *ty, int base, int disp) {
    if (indirect_value(ty)) {
        mov(g, RSI, RAX);
        lea(g, RDI, base, disp);
        gen_copy(g, (int)ty->size);
    } else if (ty->kind == TY_LDOUBLE)
        rm(g, 0xdb, false, 7, base, disp); /* fstpt */
    else if (floating(ty))
        xmm_store(g, base, disp, 0, (int)ty->size);
    else
        store(g, base, disp, RAX, (int)ty->size);
}

void gen_copy(CG *g, int size) {
    if (size <= 32) {
        int off = 0;
        for (int width = 8; width; width /= 2) {
            while (size - off >= width) {
                load(g, RDX, RSI, off, width, true);
                store(g, RDI, off, RDX, width);
                off += width;
            }
        }
    } else {
        imm(g, RCX, size);
        emit(g, 0xf3);
        emit(g, 0xa4); /* rep movsb */
    }
}

static void zero_object(CG *g, Node *n) {
    gen_addr(g, n->lhs);
    mov(g, RDI, RAX);
    clear_reg(g, RAX);
    if (n->bytes <= 32) {
        int off = 0;
        for (int width = 8; width; width /= 2) {
            while (n->bytes - (size_t)off >= (size_t)width) {
                store(g, RDI, off, RAX, width);
                off += width;
            }
        }
    } else {
        imm(g, RCX, (int64_t)n->bytes);
        emit(g, 0xf3);
        emit(g, 0xaa); /* rep stosb */
    }
}

static int reg_of(Node *n) {
    return n->kind == N_VAR ? n->var->reg : 0;
}

/* A frame slot or a dereference of a promoted pointer can be addressed
   with a single base and displacement. Never skip a compound initializer. */
static int fixed_base(Node *n, int *disp) {
    int64_t offset = 0;
    while (n->kind == N_MEMBER) {
        if (n->field->bitfield)
            return 0;
        offset += n->field->offset;
        n = n->lhs;
    }
    if (n->kind == N_DEREF && reg_of(n->lhs) && offset <= INT32_MAX) {
        *disp = (int)offset;
        return reg_of(n->lhs);
    }
    if (n->kind != N_VAR || n->var->sym || n->var->is_vla || n->var->reg)
        return 0;
    *disp = (int)(offset - n->var->offset);
    return RBP;
}

/* Use x86's address calculation for array indexing. In a[i], the base
   is either an automatic array or a pointer in a register. The index can
   itself be a full expression, evaluated once before the addressing mode. */
static bool subscript(CG *g, Node *ptr, Type *ty, int disp) {
    if (ptr->kind != N_ADD || ptr->ty->kind != TY_PTR ||
        (ty && (floating(ty) || is_complex(ty) || int128(ty))))
        return false;
    Node *a = ptr->lhs, *i = ptr->rhs;
    int base = reg_of(a);
    if (!base) {
        int offset;
        if ((a->kind != N_CAST || a->lhs->ty->kind != TY_ARRAY) && a->kind != N_ADDR)
            return false;
        if (fixed_base(a->lhs, &offset) != RBP)
            return false;
        base = RBP;
        disp += offset;
    }
    if (i->kind == N_INT) {
        int64_t d = (int64_t)(int32_t)i->val + disp;
        if (i->val != (int32_t)i->val || d != (int32_t)d)
            return false;
        if (ty)
            load_value(g, ty, base, (int)d);
        else
            lea(g, RAX, base, (int)d);
        return true;
    }
    int scale = 0;
    if (i->kind == N_MUL && i->ty->size == 8 && i->rhs->kind == N_INT) {
        int64_t k = i->rhs->val;
        scale = k == 2 ? 1 : k == 4 ? 2 : k == 8 ? 3 : 0;
        if (scale)
            i = i->lhs;
    }
    if (i->kind == N_CAST && i->ty->size == 8 && integer(i->lhs->ty) && !int128(i->lhs->ty))
        i = i->lhs; /* already sign- or zero-extended */
    int index = reg_of(i);
    if (!index) {
        gen_expr(g, i);
        index = RAX;
    }
    int width = ty && scalar(ty) ? (int)ty->size : 0;
    indexed(g, base, index, scale, disp, width, ty && ty->is_unsigned);
    return true;
}

static bool discard_assignment(CG *g, Node *n);

static void discard(CG *g, Node *expr) {
    if (!expr)
        return;
    if ((expr->kind == N_ASSIGN || expr->kind == N_UPDATE) &&
        discard_assignment(g, expr))
        return;
    int mark = g->used;
    gen_expr(g, expr);
    if (expr->ty->kind == TY_LDOUBLE)
        fp_cast(g, expr->ty, ty_void);
    g->used = mark;
}

static int save_gp(CG *g, int reg) {
    int off = slot(g, 8, 8);
    store(g, RBP, -off, reg, 8);
    return off;
}

static void restore_gp(CG *g, int reg, int off) {
    load(g, reg, RBP, -off, 8, true);
}

static int save_value(CG *g, Type *ty) {
    int off = slot(g, (int)ty->size, ty->align > 16 ? 16 : ty->align);
    gen_store(g, ty, RBP, -off);
    return off;
}

void gen_addr(CG *g, Node *n) {
    switch (n->kind) {
    case N_VAR: {
        Var *v = n->var;
        if (v->sym)
            address_symbol(g, RAX, v->sym);
        else if (v->is_vla)
            restore_gp(g, RAX, v->offset);
        else if (v->reg)
            error_tok(n->tok, "internal error: address of a register variable");
        else
            lea(g, RAX, RBP, -v->offset);
        return;
    }
    case N_DEREF:
        if (!subscript(g, n->lhs, NULL, 0))
            gen_expr(g, n->lhs);
        return;
    case N_MEMBER: {
        int disp;
        int base = fixed_base(n, &disp);
        if (base) {
            lea(g, RAX, base, disp);
            return;
        }
        gen_expr(g, n->lhs);
        if (n->field->offset > INT32_MAX) {
            /* A pointer may address a much larger record than our own
               small-code-model data sections or fixed stack frames. */
            imm(g, RCX, n->field->offset);
            alu(g, X_ADD, RAX, RCX, true);
        } else if (n->field->offset) {
            alui(g, X_ADD, RAX, (int)n->field->offset, true);
        }
        return;
    }
    case N_COMPOUND:
        discard(g, n->lhs);
        gen_addr(g, n->rhs);
        return;
    default:
        error_tok(n->tok, "expected an addressable expression");
    }
}

/* Access exactly the occupied bytes. A packed field may straddle a page
   boundary or even span nine bytes; never read a whole declared type past
   the last byte. RDI is the address, RAX the value. */
static void narrow_bits(CG *g, Field *field) {
    int shift_by = 64 - field->bit_width;
    if (shift_by) {
        shift(g, X_SHL, RAX, shift_by, true);
        shift(g, field->ty->is_unsigned ? X_SHR : X_SAR, RAX, shift_by, true);
    }
}

static void read_bits(CG *g, Field *field) {
    int low = field->bit_offset;
    int bytes = (low + field->bit_width + 7) / 8;
    int width = bytes >= 8 ? 8 : bytes >= 4 ? 4 : bytes >= 2 ? 2 : 1;
    load(g, RAX, RDI, 0, width, true);
    if (low)
        shift(g, X_SHR, RAX, low, true);
    for (int i = width; i < bytes; i++) {
        load(g, RCX, RDI, i, 1, true);
        shift(g, X_SHL, RCX, 8 * i - low, true);
        alu(g, X_OR, RAX, RCX, true);
    }
    narrow_bits(g, field);
}

static void write_bits(CG *g, Field *field) {
    int low = field->bit_offset;
    int left = field->bit_width;
    for (int i = 0; left; i++) {
        int n = left < 8 - low ? left : 8 - low;
        int mask = ((1 << n) - 1) << low;
        mov(g, RCX, RAX);
        int src = field->bit_width - left;
        if (src)
            shift(g, X_SHR, RCX, src, true);
        if (low)
            shift(g, X_SHL, RCX, low, false);
        if (n < 8) {
            alui(g, X_AND, RCX, mask, false);
            load(g, RDX, RDI, i, 1, true);
            alui(g, X_AND, RDX, ~mask, false);
            alu(g, X_OR, RCX, RDX, false);
        }
        store(g, RDI, i, RCX, 1);
        low = 0;
        left -= n;
    }
    narrow_bits(g, field);
}

static Field *bits(Node *n) {
    return n->kind == N_MEMBER && n->field->bitfield ? n->field : NULL;
}

/* A kernel may access its own data while executing at a temporary
   mapping. Direct scalar accesses follow RIP. An explicit &object
   must still produce its linked virtual address via address_symbol. */
static Symbol *kernel_data(Node *n) {
    if (!opt.kernel || n->kind != N_VAR || !n->var->sym ||
        n->var->sym->kind == SYM_TLS || !scalar(n->ty) || indirect_value(n->ty))
        return NULL;
    return n->var->sym;
}

static void data_ref(CG *g, Symbol *sym) {
    relocate(g->obj, SEC_TEXT, g->code->len - 4, REL_PC32, sym, -4);
}

static void read_lvalue(CG *g, Node *n) {
    if (n->kind == N_VAR && n->var->sym && n->var->pointer_init &&
        !n->var->address_taken && !n->var->sym->asm_referenced) {
        Reloc *r = n->var->pointer_init;
        address_symbol(g, RAX, r->sym);
        if (r->addend)
            lea(g, RAX, RAX, (int)r->addend);
        return;
    }
    Symbol *sym = kernel_data(n);
    if (sym) {
        load_value(g, n->ty, RIP, 0);
        data_ref(g, sym);
        return;
    }
    if (n->kind == N_VAR && !n->var->sym && !n->var->is_vla) {
        if (n->var->reg)
            mov(g, RAX, n->var->reg);
        else
            load_value(g, n->ty, RBP, -n->var->offset);
        return;
    }
    if (n->kind == N_DEREF) {
        if (reg_of(n->lhs)) {
            load_value(g, n->ty, reg_of(n->lhs), 0);
            return;
        }
        if (subscript(g, n->lhs, n->ty, 0))
            return;
    }
    if (n->kind == N_MEMBER && !bits(n) && n->field->offset <= INT32_MAX) {
        int disp;
        int base = fixed_base(n, &disp);
        if (base) {
            load_value(g, n->ty, base, disp);
            return;
        }
        if (n->lhs->kind == N_DEREF) {
            Node *addr = n->lhs->lhs;
            if (subscript(g, addr, n->ty, (int)n->field->offset))
                return;
        }
        gen_expr(g, n->lhs);
        load_value(g, n->ty, RAX, (int)n->field->offset);
        return;
    }
    gen_addr(g, n);
    if (bits(n)) {
        mov(g, RDI, RAX);
        read_bits(g, bits(n));
    } else {
        gen_load(g, n->ty);
    }
}

static int condition(NodeKind kind, bool uns) {
    switch (kind) {
    case N_EQ: return CC_E;
    case N_NE: return CC_NE;
    case N_LT: return uns ? CC_B : CC_L;
    case N_LE: return uns ? CC_BE : CC_LE;
    case N_GT: return uns ? CC_A : CC_G;
    case N_GE: return uns ? CC_AE : CC_GE;
    default: fatal("invalid comparison");
    }
}

static int logic_op(NodeKind kind) {
    switch (kind) {
    case N_ADD: return X_ADD;
    case N_SUB: return X_SUB;
    case N_BITAND: return X_AND;
    case N_BITOR: return X_OR;
    case N_BITXOR: return X_XOR;
    default: return -1;
    }
}

/* In statement position the assignment need not also produce RAX. */
static bool discard_assignment(CG *g, Node *n) {
    Type *ty = n->lhs->ty;
    if (ty->is_atomic || !scalar(ty) || floating(ty) || indirect_value(ty))
        return false;
    int reg = reg_of(n->lhs);
    Node *rhs = n->rhs;
    bool wide = ty->size == 8;
    if (n->kind == N_UPDATE) {
        int op = logic_op(n->op);
        if (ty->size < 4 || n->calc->size != ty->size ||
            floating(n->calc) || is_complex(n->calc) || op < 0)
            return false;
        if (!reg) {
            int disp;
            int base = fixed_base(n->lhs, &disp);
            if (!base || ty->is_volatile)
                return false;
            if (rhs->kind == N_INT && (!wide || rhs->val == (int32_t)rhs->val)) {
                int32_t val = (int32_t)rhs->val;
                bool small = val == (int8_t)val;
                rm(g, small ? 0x83 : 0x81, wide, op, base, disp);
                if (small)
                    emit(g, (unsigned char)val);
                else
                    emit32(g, (uint32_t)val);
            } else if (reg_of(rhs)) {
                rm(g, 1 + 8 * op, wide, reg_of(rhs), base, disp);
            } else {
                return false;
            }
            return true;
        }
        if (rhs->kind == N_INT && (!wide || rhs->val == (int32_t)rhs->val))
            alui(g, op, reg, (int32_t)rhs->val, wide);
        else if (reg_of(rhs))
            alu(g, op, reg, reg_of(rhs), wide);
        else {
            /* A promoted object has no aliases. Keep it in place while
               evaluating the RHS, then consume the accumulator directly. */
            int mark = g->used;
            gen_expr(g, rhs);
            alu(g, op, reg, RAX, wide);
            g->used = mark;
        }
        if (!wide && !ty->is_unsigned)
            rr(g, 0x63, true, reg, reg);
        return true;
    }
    if (reg) {
        if (rhs->kind == N_INT)
            constant(g, reg, rhs->val);
        else if (reg_of(rhs))
            mov(g, reg, reg_of(rhs));
        else
            return false;
        return true;
    }
    int disp;
    int base = fixed_base(n->lhs, &disp);
    if (!base)
        return false;
    if (reg_of(rhs)) {
        store(g, base, disp, reg_of(rhs), (int)ty->size);
        return true;
    }
    if (rhs->kind != N_INT || (wide && rhs->val != (int32_t)rhs->val))
        return false;
    if (ty->size == 2)
        emit(g, 0x66);
    rm(g, ty->size == 1 ? 0xc6 : 0xc7, wide, 0, base, disp);
    if (ty->size < 4) {
        emit(g, (unsigned char)rhs->val);
        if (ty->size == 2)
            emit(g, (unsigned char)((uint64_t)rhs->val >> 8));
    } else {
        emit32(g, (uint32_t)rhs->val);
    }
    return true;
}

static void finish_integer(CG *g, Type *ty) {
    /* Every 32-bit ALU destination implicitly zero-extends. */
    if (ty->size < 4 || (ty->size == 4 && !ty->is_unsigned))
        normalize(g, ty);
}

void int_binary(CG *g, NodeKind op, Type *ty) {
    bool wide = ty->size == 8;
    bool uns = ty->is_unsigned;
    if (op >= N_EQ && op <= N_GE) {
        alu(g, X_CMP, RAX, RCX, wide);
        setcc(g, condition(op, uns), RAX);
        return;
    }
    switch (op) {
    case N_SHL:
    case N_SHR:
        shift(g, op == N_SHL ? X_SHL : uns ? X_SHR : X_SAR, RAX, -1, wide);
        break;
    case N_MUL:
        rr(g, 0x0faf, wide, RAX, RCX);
        break;
    case N_DIV:
    case N_MOD:
        if (uns)
            clear_reg(g, RDX);
        else {
            if (wide)
                emit(g, 0x48);
            emit(g, 0x99); /* cdq / cqo */
        }
        rr(g, 0xf7, wide, uns ? 6 : 7, RCX);
        if (op == N_MOD)
            mov(g, RAX, RDX);
        break;
    default: {
        int operation = logic_op(op);
        if (operation < 0)
            fatal("unknown binary operation");
        alu(g, operation, RAX, RCX, wide);
    }
    }
    finish_integer(g, ty);
}

/* Generate an operand without touching the accumulator if possible. */
static bool quick_rhs(CG *g, Node *n) {
    if (int128(n->ty))
        return false;
    if (n->kind == N_INT) {
        constant(g, RCX, n->val);
        return true;
    }
    if (n->kind == N_CAST && n->ty->size == 8 && !int128(n->lhs->ty) &&
        (integer(n->ty) || n->ty->kind == TY_PTR) &&
        (integer(n->lhs->ty) || n->lhs->ty->kind == TY_PTR))
        n = n->lhs;
    if (reg_of(n)) {
        mov(g, RCX, reg_of(n));
        return true;
    }
    int disp;
    int base = fixed_base(n, &disp);
    if (!base || !(integer(n->ty) || n->ty->kind == TY_PTR))
        return false;
    load(g, RCX, base, disp, (int)n->ty->size, n->ty->is_unsigned);
    return true;
}

static void right_operand(CG *g, Node *rhs) {
    if (!quick_rhs(g, rhs)) {
        int left = save_gp(g, RAX);
        gen_expr(g, rhs);
        mov(g, RCX, RAX);
        restore_gp(g, RAX, left);
    }
}

static void compare(CG *g, Type *ty, Node *rhs) {
    bool wide = ty->size == 8;
    if (rhs->kind == N_INT && (!wide || rhs->val == (int32_t)rhs->val)) {
        if (rhs->val)
            alui(g, X_CMP, RAX, (int32_t)rhs->val, wide);
        else
            test_reg(g, RAX, wide);
    } else if (rhs->kind == N_VAR && rhs->var->reg) {
        alu(g, X_CMP, RAX, rhs->var->reg, wide);
    } else {
        right_operand(g, rhs);
        alu(g, X_CMP, RAX, RCX, wide);
    }
}

static bool immediate_op(CG *g, NodeKind op, Type *ty, int64_t value) {
    bool wide = ty->size == 8;
    if (wide && value != (int32_t)value)
        return false;
    int32_t val = (int32_t)value;
    int operation = logic_op(op);
    if (operation >= 0)
        alui(g, operation, RAX, val, wide);
    else if (op == N_SHL || op == N_SHR)
        shift(g, op == N_SHL ? X_SHL : ty->is_unsigned ? X_SHR : X_SAR, RAX, val & 63, wide);
    else if (op == N_MUL && val > 1 && !(val & (val - 1))) {
        int count = 0;
        while ((val >>= 1) > 0)
            count++;
        shift(g, X_SHL, RAX, count, wide);
    } else if (op == N_MUL) {
        if (val == (int8_t)val) {
            rr(g, 0x6b, wide, RAX, RAX);
            emit(g, (unsigned char)val);
        } else {
            rr(g, 0x69, wide, RAX, RAX);
            emit32(g, (uint32_t)val);
        }
    } else {
        return false;
    }
    finish_integer(g, ty);
    return true;
}

static void combine(CG *g, NodeKind op, Type *ty, Node *rhs) {
    if (int128(ty)) {
        wide_binary(g, op, ty, rhs);
    } else if (is_complex(ty)) {
        cx_binary(g, op, ty, rhs);
    } else if (floating(ty)) {
        int left = save_value(g, ty);
        gen_expr(g, rhs);
        fp_binary(g, op, ty, left);
    } else if (op >= N_EQ && op <= N_GE) {
        compare(g, ty, rhs);
        setcc(g, condition(op, ty->is_unsigned), RAX);
    } else if (rhs->kind == N_INT && immediate_op(g, op, ty, rhs->val)) {
        return;
    } else if (rhs->kind == N_VAR && rhs->var->reg && (op == N_MUL || logic_op(op) >= 0)) {
        if (op == N_MUL)
            rr(g, 0x0faf, ty->size == 8, RAX, rhs->var->reg);
        else
            alu(g, logic_op(op), RAX, rhs->var->reg, ty->size == 8);
        finish_integer(g, ty);
    } else {
        right_operand(g, rhs);
        int_binary(g, op, ty);
    }
}

static void duplicate_ld(CG *g, Type *ty) {
    if (ty->kind == TY_LDOUBLE) {
        emit(g, 0xd9);
        emit(g, 0xc0); /* fld st(0) */
    }
}

/* A complex lvalue can itself call a function, e.g. (*next())++.
   Compute that address once, keeping it live across evaluation of the RHS. */
static void assign_value(CG *g, Node *n) {
    Node *lhs = n->lhs;
    Type *ty = lhs->ty;
    bool update = n->kind == N_UPDATE;
    if (update && ty->is_atomic) {
        atomic_update(g, n);
        return;
    }
    int disp = 0, reg = reg_of(lhs);
    Symbol *sym = kernel_data(lhs);
    int base = sym ? RIP : reg ? 0 : fixed_base(lhs, &disp);
    /* A compound assignment must use the same address twice. A general
       RHS may update the pointer itself, so keep its original value. */
    if (base && !sym && base != RBP && update && n->rhs->kind != N_INT && !reg_of(n->rhs)) {
        base = 0;
        disp = 0;
    }
    bool local = reg || base;
    Field *field = bits(lhs);
    int address = 0, old = 0;
    if (!local) {
        gen_addr(g, lhs);
        address = save_gp(g, RAX);
    }
    if (update) {
        if (reg)
            mov(g, RAX, reg);
        else if (local) {
            load_value(g, ty, base, disp);
            if (sym)
                data_ref(g, sym);
        } else if (field) {
            mov(g, RDI, RAX);
            read_bits(g, field);
        } else {
            gen_load(g, ty);
        }
        if (n->post) {
            duplicate_ld(g, ty);
            old = save_value(g, ty);
        }
        gen_cast(g, ty, n->calc);
        combine(g, n->op, n->calc, n->rhs);
        gen_cast(g, n->calc, ty);
    } else {
        gen_expr(g, n->rhs);
    }
    if (reg) {
        mov(g, reg, RAX);
    } else {
        if (!local) {
            base = RDI;
            restore_gp(g, RDI, address);
        }
        if (field) {
            write_bits(g, field);
        } else if (indirect_value(ty)) {
            mov(g, RSI, RAX);
            if (local)
                lea(g, RDI, base, disp);
            mov(g, RAX, RDI);
            gen_copy(g, (int)ty->size);
        } else if (ty->is_atomic) {
            mov(g, RCX, RAX);
            if (ty->size == 2)
                emit(g, 0x66);
            rm(g, ty->size == 1 ? 0x86 : 0x87, ty->size == 8, RCX, base, disp);
        } else {
            if (!old)
                duplicate_ld(g, ty);
            gen_store(g, ty, base, disp);
        }
        if (sym)
            data_ref(g, sym);
    }
    if (old)
        load_value(g, ty, RBP, -old);
}

/* Count bits in parallel, without requiring the optional POPCNT extension. */
static void popcount(CG *g, bool wide) {
    if (!wide)
        rr(g, 0x89, false, RAX, RAX);
    mov(g, RCX, RAX);
    shift(g, X_SHR, RCX, 1, true);
    imm(g, RDX, 0x5555555555555555LL);
    alu(g, X_AND, RCX, RDX, true);
    alu(g, X_SUB, RAX, RCX, true);
    mov(g, RCX, RAX);
    shift(g, X_SHR, RCX, 2, true);
    imm(g, RDX, 0x3333333333333333LL);
    alu(g, X_AND, RAX, RDX, true);
    alu(g, X_AND, RCX, RDX, true);
    alu(g, X_ADD, RAX, RCX, true);
    mov(g, RCX, RAX);
    shift(g, X_SHR, RCX, 4, true);
    alu(g, X_ADD, RAX, RCX, true);
    imm(g, RDX, 0x0f0f0f0f0f0f0f0fLL);
    alu(g, X_AND, RAX, RDX, true);
    imm(g, RDX, 0x0101010101010101LL);
    rr(g, 0x0faf, true, RAX, RDX);
    shift(g, X_SHR, RAX, 56, true);
}

static void frame_address(CG *g, Node *n) {
    g->need_frame = true;
    mov(g, RAX, RBP);
    if (n->lhs->val) {
        Jump again = {0};
        imm(g, RCX, n->lhs->val);
        bind_jump(g, &again);
        load(g, RAX, RAX, 0, 8, true);
        alui(g, X_SUB, RCX, 1, false);
        jcc(g, CC_NE, &again);
    }
    if (n->builtin == BI_RETURN_ADDRESS)
        load(g, RAX, RAX, 8, 8, true);
}

static void builtin(CG *g, Node *n) {
    if (n->builtin == BI_PREFETCH) {
        static const int locality[] = { 0, 3, 2, 1 };
        gen_expr(g, n->lhs);
        rm(g, 0x0f18, false, locality[n->lhs->next->next->val], RAX, 0);
    } else if (n->builtin == BI_FRAME_ADDRESS || n->builtin == BI_RETURN_ADDRESS) {
        frame_address(g, n);
    } else if (n->builtin == BI_OVERFLOW || n->builtin == BI_OVERFLOW_P) {
        gen_overflow(g, n);
    } else if (n->builtin == BI_CONSTANT_P || n->builtin == BI_OBJECT_SIZE) {
        int64_t value;
        if (!fold_builtin(n, &value))
            error_tok(n->tok, "cannot evaluate builtin");
        constant(g, RAX, value);
    } else if (n->builtin >= BI_ATOMIC_LOAD && n->builtin <= BI_FENCE) {
        gen_atomic(g, n);
    } else if (n->builtin <= BI_SQRT) {
        fp_builtin(g, n);
    } else if (n->builtin == BI_TRAP) {
        emit(g, 0x0f);
        emit(g, 0x0b); /* ud2 */
        stop_flow(g);
    } else {
        gen_expr(g, n->lhs);
        bool wide = n->lhs->ty->size == 8;
        if (n->builtin == BI_BSWAP) {
            if (n->lhs->ty->size == 2) {
                emit(g, 0x66);
                shift(g, X_ROL, RAX, 8, false);
            } else {
                if (wide)
                    emit(g, 0x48);
                emit(g, 0x0f);
                emit(g, 0xc8);
            }
        } else if (n->builtin == BI_POPCOUNT) {
            popcount(g, wide);
        } else if (n->builtin == BI_CTZ || n->builtin == BI_FFS) {
            rr(g, 0x0fbc, wide, RAX, RAX);
            if (n->builtin == BI_FFS) {
                /* BSF leaves ZF set and its result undefined for zero.
                   Select -1 in that case, then convert to a 1-based index. */
                imm(g, RCX, UINT32_MAX);
                rr(g, 0x0f40 | CC_E, false, RAX, RCX);
                alui(g, X_ADD, RAX, 1, false);
            }
        } else {
            rr(g, 0x0fbd, wide, RAX, RAX);
            alui(g, X_XOR, RAX, wide ? 63 : 31, false);
        }
    }
}

static void restore_stack(CG *g, Node *n) {
    if (n->rhs && !stopped(g))
        restore_gp(g, RSP, n->rhs->var->offset);
}

/* Internal forward-only joins are entry points only when referenced.
   Loop heads, named labels and case labels always use bind_jump. */
static void join(CG *g, Jump *target) {
    if (target->last)
        bind_jump(g, target);
}

static void conditional_expr(CG *g, Node *n) {
    Jump other = {0}, done = {0};
    branch_if(g, n->ctrl->cond, &other, false);
    gen_expr(g, n->ctrl->then);
    if (!stopped(g))
        jmp(g, &done);
    bind_jump(g, &other);
    gen_expr(g, n->ctrl->els);
    join(g, &done);
}

static void logical_expr(CG *g, Node *n) {
    Jump fail = {0}, done = {0};
    branch_if(g, n, &fail, false);
    imm(g, RAX, 1);
    jmp(g, &done);
    bind_jump(g, &fail);
    clear_reg(g, RAX);
    bind_jump(g, &done);
}

static void emit_expr(CG *g, Node *n) {
    if (opt.no_simd && (floating(n->ty) || is_complex(n->ty)))
        error_tok(n->tok, "floating-point expression with floating registers disabled");
    switch (n->kind) {
    case N_LABEL_ADDR:
        n->label->asm_only = false;
        if (!n->label->sym)
            n->label->sym = symbol(g->obj, format(".Lhaya.addr.%d", g->obj->symbols.len), true);
        address_symbol(g, RAX, n->label->sym);
        return;
    case N_NOP:
        return;
    case N_INT:
        if (int128(n->ty))
            wide_constant(g, n);
        else
            constant(g, RAX, n->val);
        return;
    case N_FLOAT:
        fp_constant(g, n);
        return;
    case N_COMPLEX:
        cx_pair(g, n);
        return;
    case N_VAR:
    case N_MEMBER:
    case N_DEREF:
    case N_COMPOUND:
        read_lvalue(g, n);
        /* A narrowed or discarded volatile value still requires reading
           its entire representation. Snapshot before the consumer chooses
           which half or component it needs. */
        if (n->ty->is_volatile && (int128(n->ty) || is_complex(n->ty))) {
            int off = save_value(g, n->ty);
            g->live = off;
            lea(g, RAX, RBP, -off);
        }
        return;
    case N_ADDR:
        gen_addr(g, n->lhs);
        return;
    case N_CAST:
        gen_expr(g, n->lhs);
        gen_cast(g, n->lhs->ty, n->ty);
        return;
    case N_NEG:
    case N_BITNOT:
        gen_expr(g, n->lhs);
        if (int128(n->ty)) {
            wide_unary(g, n->kind);
        } else if (is_complex(n->ty)) {
            cx_unary(g, n->kind, n->ty);
        } else if (floating(n->ty)) {
            fp_neg(g, n->ty);
        } else {
            rr(g, 0xf7, n->ty->size == 8, n->kind == N_NEG ? 3 : 2, RAX);
            finish_integer(g, n->ty);
        }
        return;
    case N_NOT:
        gen_expr(g, n->lhs);
        if (floating(n->lhs->ty) || indirect_value(n->lhs->ty))
            gen_cast(g, n->lhs->ty, ty_bool);
        test_reg(g, RAX, true);
        setcc(g, CC_E, RAX);
        return;
    case N_COND:
        conditional_expr(g, n);
        return;
    case N_COMMA:
        discard(g, n->lhs);
        gen_expr(g, n->rhs);
        return;
    case N_LAND:
    case N_LOR:
        logical_expr(g, n);
        return;
    case N_CALL:
        gen_call(g, n);
        return;
    case N_BUILTIN:
        builtin(g, n);
        return;
    case N_VA_START:
    case N_VA_END:
    case N_VA_COPY:
    case N_VA_ARG:
        gen_va(g, n);
        return;
    case N_ALLOCA:
    case N_VLA: {
        g->dynamic_stack = true;
        gen_expr(g, n->lhs);
        int align = 16;
        if (n->kind == N_VLA) {
            if (n->var->align > align)
                align = n->var->align;
            if (n->rhs)
                store(g, RBP, -n->rhs->var->offset, RSP, 8);
        }
        /* Commit the fully aligned pointer in one step. In a realigned
           frame a second AND on RSP would confuse the ORC unwinder. */
        rr(g, 0xf7, true, 3, RAX); /* negq %rax */
        alu(g, X_ADD, RAX, RSP, true);
        alui(g, X_AND, RAX, -align, true);
        mov(g, RSP, RAX);
        if (n->kind == N_VLA)
            store(g, RBP, -n->var->offset, RAX, 8);
        return;
    }
    case N_ZERO:
        zero_object(g, n);
        return;
    case N_COPY: {
        gen_addr(g, n->lhs);
        int dest = save_gp(g, RAX);
        gen_expr(g, n->rhs);
        mov(g, RSI, RAX);
        restore_gp(g, RDI, dest);
        gen_copy(g, (int)n->bytes);
        return;
    }
    case N_ASSIGN:
    case N_UPDATE:
        assign_value(g, n);
        return;
    case N_STMT_EXPR:
        for (Node *s = n->body; s; s = s->next) {
            if (!s->next && s->kind == N_EXPR && n->ty->kind != TY_VOID)
                gen_expr(g, s->lhs);
            else
                statement(g, s);
        }
        restore_stack(g, n);
        return;
    default:
        if (n->kind >= N_ADD && n->kind <= N_GE) {
            Node *left = n->lhs, *right = n->rhs;
            if (reg_of(left) && right->kind != N_INT && !reg_of(right) &&
                (n->kind == N_ADD || n->kind == N_MUL || n->kind == N_BITAND ||
                 n->kind == N_BITOR || n->kind == N_BITXOR)) {
                left = n->rhs;
                right = n->lhs;
            }
            gen_expr(g, left);
            combine(g, n->kind, n->lhs->ty, right);
            return;
        }
        error_tok(n->tok, "internal error: unknown expression %d", n->kind);
    }
}

void gen_expr(CG *g, Node *n) {
    if (++g->depth > 8192)
        error_tok(n->tok, "expression too deeply nested");
    int mark = g->used;
    emit_expr(g, n);
    /* A pointer into an aggregate temporary can outlive the subexpression
       which produced it. Those slots expire only at a full expression. */
    if (n->ty->kind == TY_VOID || (integer(n->ty) && !int128(n->ty)) || floating(n->ty))
        g->used = mark;
    g->depth--;
}

/* Keep comparisons in flags through a conditional branch. In particular,
   && and || need no boolean temporaries, including when nested. */
static void branch_if(CG *g, Node *n, Jump *target, bool yes) {
    if (n->kind == N_INT) {
        if ((n->val != 0 || (int128(n->ty) && n->hi != 0)) == yes)
            jmp(g, target);
        return;
    }
    if (n->kind == N_NOT) {
        branch_if(g, n->lhs, target, !yes);
        return;
    }
    if (n->kind == N_CAST && (integer(n->lhs->ty) || n->lhs->ty->kind == TY_PTR) &&
        (n->ty->kind == TY_BOOL || (integer(n->ty) && n->ty->size >= n->lhs->ty->size))) {
        branch_if(g, n->lhs, target, yes);
        return;
    }
    if (reg_of(n)) {
        test_reg(g, reg_of(n), true);
        jcc(g, yes ? CC_NE : CC_E, target);
        return;
    }
    if (n->kind == N_LAND || n->kind == N_LOR) {
        bool short_value = n->kind == N_LOR;
        Jump skip = {0};
        branch_if(g, n->lhs, yes == short_value ? target : &skip, short_value);
        branch_if(g, n->rhs, target, yes);
        join(g, &skip);
        return;
    }
    int mark = g->used;
    int cc = CC_NE;
    if (n->kind >= N_EQ && n->kind <= N_GE && !floating(n->lhs->ty) && !indirect_value(n->lhs->ty)) {
        int reg = reg_of(n->lhs);
        bool wide = n->lhs->ty->size == 8;
        if (reg && reg_of(n->rhs))
            alu(g, X_CMP, reg, reg_of(n->rhs), wide);
        else if (reg && n->rhs->kind == N_INT &&
                 (!wide || n->rhs->val == (int32_t)n->rhs->val))
            alui(g, X_CMP, reg, (int32_t)n->rhs->val, wide);
        else {
            gen_expr(g, n->lhs);
            compare(g, n->lhs->ty, n->rhs);
        }
        cc = condition(n->kind, n->lhs->ty->is_unsigned);
    } else {
        gen_expr(g, n);
        if (floating(n->ty) || indirect_value(n->ty))
            gen_cast(g, n->ty, ty_bool);
        test_reg(g, RAX, true);
    }
    jcc(g, yes ? cc : cc ^ 1, target);
    g->used = mark;
}

Jump *label_jump(Label *label) {
    if (!label->aux)
        label->aux = NEW(Jump);
    return label->aux;
}

static void compare_case(CG *g, int64_t key, bool wide) {
    if (!wide || key == (int32_t)key) {
        alui(g, X_CMP, RAX, (int32_t)key, wide);
    } else {
        imm(g, RCX, key);
        alu(g, X_CMP, RAX, RCX, true);
    }
}

/* Linear leaves avoid extra branches for short switches. The parser sorts
   and checks ranges, so we can bisect larger switches without a table. */
static void dispatch(CG *g, Node **cases, int count, Type *ty, Jump *miss) {
    bool wide = ty->size == 8;
    int below = ty->is_unsigned ? CC_B : CC_L;
    int at_most = ty->is_unsigned ? CC_BE : CC_LE;
    if (count <= 4) {
        for (int i = 0; i < count; i++) {
            Node *c = cases[i];
            compare_case(g, c->arm->lo, wide);
            if (c->arm->lo == c->arm->hi) {
                jcc(g, CC_E, label_jump(c->arm->target));
            } else {
                jcc(g, below, miss);
                compare_case(g, c->arm->hi, wide);
                jcc(g, at_most, label_jump(c->arm->target));
            }
        }
        jmp(g, miss);
        return;
    }
    int mid = count / 2;
    Node *c = cases[mid];
    Jump lower = {0};
    compare_case(g, c->arm->lo, wide);
    jcc(g, below, &lower);
    if (c->arm->lo != c->arm->hi)
        compare_case(g, c->arm->hi, wide);
    jcc(g, at_most, label_jump(c->arm->target));
    dispatch(g, cases + mid + 1, count - mid - 1, ty, miss);
    bind_jump(g, &lower);
    dispatch(g, cases, mid, ty, miss);
}

static void switch_stmt(CG *g, Node *n) {
    Jump done = {0};
    Jump *brk = g->brk;
    gen_expr(g, n->ctrl->cond);
    g->brk = &done;
    int count = 0;
    for (Node *c = n->ctrl->cases; c; c = c->arm->next)
        count++;
    Node *small[16];
    Node **cases = count <= 16 ? small : ARRAY(Node *, count);
    int i = 0;
    for (Node *c = n->ctrl->cases; c; c = c->arm->next)
        cases[i++] = c;
    Jump *miss = n->ctrl->defcase ? label_jump(n->ctrl->defcase->arm->target) : &done;
    dispatch(g, cases, count, n->ctrl->cond->ty, miss);
    statement(g, n->body);
    join(g, &done);
    g->brk = brk;
}

/* Statement locations move together with the body when the provisional
   stack frame is shortened. Do not retain any AST pointers past codegen. */
static void location(CG *g, Node *n) {
    if (!n || !n->tok || !n->tok->file || n->tok->line <= 0)
        return;
    DebugLine *row = NEW(DebugLine);
    row->offset = g->code->len - g->fn->var->sym->value;
    row->token = n->tok;
    push(&g->lines, row);
}

static void loop(CG *g, Node *n) {
    Jump *brk = g->brk, *cont = g->cont;
    Jump done = {0}, start = {0}, step = {0}, test = {0};
    if (n->ctrl->init)
        statement(g, n->ctrl->init);
    if (n->kind == N_FOR && n->ctrl->cond)
        jmp(g, &test);
    bind_jump(g, &start);
    g->brk = &done;
    g->cont = &step;
    statement(g, n->body);
    g->brk = brk;
    g->cont = cont;
    join(g, &step);
    if (opt.debug)
        location(g, n->ctrl->inc);
    discard(g, n->ctrl->inc);
    join(g, &test);
    if (opt.debug)
        location(g, n->ctrl->cond);
    if (n->ctrl->cond) {
        if (!stopped(g) || n->ctrl->cond->kind != N_INT)
            branch_if(g, n->ctrl->cond, &start, true);
    } else if (!stopped(g)) {
        jmp(g, &start);
    }
    join(g, &done);
    restore_stack(g, n);
}

/* A single-byte NOP keeps the native branch graph valid until the
   assembly printer substitutes a GNU template at this exact position. */
void asm_fragment(CG *g, const char *text) {
    if (!opt.assembly)
        error_tok(g->fn->var->tok, "this assembly template requires -S");
    AsmFragment *f = NEW(AsmFragment);
    f->offset = g->code->len;
    f->text = (char *)text;
    push(&g->obj->fragments, f);
    emit(g, 0x90);
}

static void statement(CG *g, Node *n) {
    int mark = g->used;
    int saved_live = g->live;
    while (n->kind == N_CASE || n->kind == N_LABEL) {
        if (n->kind == N_LABEL)
            push(&g->code_labels, n->label);
        bind_jump(g, label_jump(n->kind == N_CASE ? n->arm->target : n->label));
        n = n->lhs;
    }
    if (opt.debug && n->kind != N_BLOCK && n->kind != N_NOP && n->kind != N_RETAIN)
        location(g, n);
    switch (n->kind) {
    case N_NOP:
        break;
    case N_RETAIN:
        push(&g->obj->retained, n->var->sym);
        break;
    case N_BLOCK:
        for (Node *s = n->body; s; s = s->next)
            statement(g, s);
        restore_stack(g, n);
        break;
    case N_EXPR:
        discard(g, n->lhs);
        break;
    case N_RETURN:
        return_value(g, n->lhs);
        if (!stopped(g))
            jmp(g, &g->ret);
        break;
    case N_IF: {
        Jump other = {0}, done = {0};
        branch_if(g, n->ctrl->cond, &other, false);
        statement(g, n->ctrl->then);
        if (n->ctrl->els && !stopped(g))
            jmp(g, &done);
        join(g, &other);
        if (n->ctrl->els) {
            statement(g, n->ctrl->els);
            join(g, &done);
        }
        break;
    }
    case N_FOR:
    case N_DO:
        loop(g, n);
        break;
    case N_SWITCH:
        switch_stmt(g, n);
        break;
    case N_ASM:
        gen_asm(g, n);
        break;
    case N_INDIRECT_GOTO:
        gen_expr(g, n->lhs);
        indirect_branch(g, false);
        stop_flow(g);
        break;
    case N_BREAK:
    case N_CONTINUE:
    case N_GOTO:
        restore_stack(g, n);
        jmp(g, n->kind == N_BREAK ? g->brk :
               n->kind == N_CONTINUE ? g->cont : label_jump(n->label));
        break;
    default:
        error_tok(n->tok, "internal error: unknown statement %d", n->kind);
    }
    g->used = mark;
    g->live = saved_live;
}

static void patch32(CG *g, size_t pos, int32_t value) {
    memcpy(g->code->data + pos, &value, sizeof(value));
}

static int local_alignment(Var *v) {
    if (v->ty->kind == TY_ARRAY && v->ty->size >= 16 && v->align < 16)
        return 16;
    return v->align;
}

void codegen(Object *obj, Function *fn) {
    CG cg = {0};
    CG *g = &cg;
    g->fn = fn;
    g->obj = obj;
    g->code = &obj->sec[SEC_TEXT].buf;
    int boundary = fn->var->ty->ms_abi ? 16 : sysv_boundary();
    g->stack_align = boundary;
    Symbol *sym = fn->var->sym;
    Vec *relocs = &obj->sec[SEC_TEXT].relocs;
    int first_reloc = relocs->len;
    int first_asm = obj->fragments.len;
    sym->sec = SEC_TEXT;
    sym->kind = SYM_FUNC;
    int align = fn->var->align < 16 ? 16 : fn->var->align;
    sym->value = section_alloc(obj, SEC_TEXT, 0, align);
    if (opt.sibling_calls)
        find_sibling(fn, &g->tail);
    bool realign = !opt.optimize || fn->realign ||
                   (boundary < 16 && fn->uses_va && !opt.no_simd);
    for (Var *v = fn->locals; !realign && v; v = v->next)
        realign = local_alignment(v) > boundary;
    if (realign)
        g->incoming = slot(g, 8, 8);
    int saved[16] = {0};
    int simd = 0;
    if (fn->var->ty->ms_abi) {
        sym->ms_frame = true;
        saved[RSI] = slot(g, 8, 8);
        saved[RDI] = slot(g, 8, 8);
        /* A SysV callee may destroy XMM6..15. The scalar backend uses
           only volatile registers in leaf functions without inline asm. */
        if (!opt.no_simd && (!opt.optimize || fn->calls || fn->has_asm))
            simd = slot(g, 10 * 16, 16);
    }
    if (fn->has_asm) {
        saved[RBX] = slot(g, 8, 8);
        for (int r = R12; r <= R15; r++)
            saved[r] = slot(g, 8, 8);
    }
    bool homes = false;
    for (Var *v = g->tail.forward ? NULL : fn->locals; v; v = v->next) {
        if (v->reg == RBX || v->reg >= R12)
            saved[v->reg] = slot(g, 8, 8);
        if (v->reg)
            continue;
        homes = true;
        if (v->shared)
            v->offset = v->shared->offset;
        else if (v->is_vla)
            v->offset = slot(g, 8, 8);
        else {
            if (v->ty->size < 0 || v->ty->size > INT32_MAX)
                error_tok(v->tok, "invalid automatic object size");
            int size = (int)v->ty->size;
            if (v->is_param && indirect_value(v->ty))
                size = (int)align_up(size, 8);
            v->offset = slot(g, size, local_alignment(v));
        }
    }
    /* Use a dynamic realignment pointer in R10, the register understood by
       the kernel ORC unwinder. Copy the return address so frame pointers
       still form a chain, even across two differently aligned frames. */
    size_t align_pos = 0;
    if (realign) {
        lea(g, R10, RSP, 8);
        rr(g, 0x81, true, X_AND, RSP);
        align_pos = g->code->len;
        emit32(g, 0);
        rm(g, 0xff, false, 6, R10, -8); /* pushq -8(%r10) */
    }
    emit(g, 0x55);
    mov(g, RBP, RSP);
    rr(g, 0x81, true, X_SUB, RSP);
    size_t frame_pos = g->code->len;
    emit32(g, 0);
    if (realign)
        store(g, RBP, -g->incoming, R10, 8);
    for (int i = RBX; i <= R15; i++)
        if (saved[i])
            store(g, RBP, -saved[i], i, 8);
    if (simd)
        for (int i = 6; i <= 15; i++)
            xmm_store(g, RBP, -simd + 16 * (i - 6), i, 16);
    if (g->tail.loop)
        bind_jump(g, &g->repeat);
    if (!g->tail.forward)
        gen_params(g);
    bool fallthrough = true;
    for (Node *s = fn->body->body; s; s = s->next) {
        if (g->tail.forward) {
            if (opt.debug)
                location(g, s);
            fallthrough = false;
            break;
        }
        if (!s->next && s->kind == N_RETURN) {
            if (opt.debug)
                location(g, s);
            return_value(g, s->lhs);
            fallthrough = false;
        } else {
            statement(g, s);
        }
    }
    if (fallthrough && !stopped(g) && !strcmp(fn->var->name, "main"))
        clear_reg(g, RAX);
    join(g, &g->ret);
    bool leaf = g->tail.forward ||
                (!realign && !fn->calls && !fn->has_asm && !g->dynamic_stack);
    int frame = (int)align_up(g->max_used, boundary);
    if (opt.frame_limit && (unsigned)frame >= opt.frame_limit)
        warn_tok(fn->var->tok, "frame size of '%s' is %d bytes, larger than %u",
                 fn->var->name, frame, opt.frame_limit - 1);
    bool omit = leaf && !homes && !frame && !fn->uses_va &&
                !opt.frame_pointer && !g->need_frame;
    if (realign)
        patch32(g, align_pos, -g->stack_align);
    else if (g->stack_align > boundary)
        error_tok(fn->var->tok, "internal error: unanticipated stack alignment");
    if (!stopped(g)) {
        for (int i = RBX; i <= R15; i++)
            if (saved[i])
                restore_gp(g, i, saved[i]);
        if (simd)
            for (int i = 6; i <= 15; i++)
                xmm_load(g, i, RBP, -simd + 16 * (i - 6), 16);
        if (realign) {
            restore_gp(g, R10, g->incoming);
            emit(g, 0xc9);
            lea(g, RSP, R10, -8);
        } else if (!omit) {
            emit(g, 0xc9); /* leave */
        }
        function_return(g);
    }
    if (g->edges.len)
        compact_flow(g, first_reloc, first_asm);

    /* The final frame size becomes known only after allocating expression
       temporaries. Shrink the reserved prologue. The body moves as a unit,
       so labels and local branches retain their relative distances. */
    bool red_zone = leaf && frame <= 128 && !sym->ms_frame && !opt.no_red_zone && !opt.freestanding;
    int trim = 0;
    if (omit) {
        trim = 11;             /* push rbp, mov rbp,rsp, sub rsp,imm32 */
    } else if (!frame || red_zone) {
        trim = 7;
    } else if (frame <= 127) {
        g->code->data[frame_pos - 2] = 0x83; /* sub rsp,imm8 */
        g->code->data[frame_pos] = (unsigned char)frame;
        trim = 3;
    } else {
        patch32(g, frame_pos, frame);
    }
    if (trim) {
        size_t body = frame_pos + 4;
        memmove(g->code->data + body - trim, g->code->data + body, g->code->len - body);
        g->code->len -= trim;
        for (int i = first_reloc; i < relocs->len; i++) {
            Reloc *r = relocs->data[i];
            r->offset -= trim;
        }
    }
    sym->size = g->code->len - sym->value;
    for (int i = first_asm; i < obj->fragments.len; i++) {
        AsmFragment *f = obj->fragments.data[i];
        f->offset -= trim;
    }
    for (int i = 0; i < g->code_labels.len; i++) {
        Label *label = g->code_labels.data[i];
        if (label->sym) {
            label->sym->sec = SEC_TEXT;
            label->sym->value = label_jump(label)->offset - 1 - trim;
        }
    }
    if (opt.debug) {
        for (int i = 0; i < g->lines.len; i++) {
            DebugLine *row = g->lines.data[i];
            row->offset -= trim;
        }
        debug_function(obj, sym, fn->var->tok, &g->lines);
    }
}
