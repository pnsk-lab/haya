#include "x64.h"

/* The SysV register banks are independent. A two-eightbyte argument that
   cannot fit in both is passed wholly on the stack, using neither bank.
   The same classifier drives calls, parameter homes, returns and va_arg. */
static const int gp_args[] = { RDI, RSI, RDX, RCX, R8, R9 };
static const int gp_results[] = { RAX, RDX };
static const int ms_args[] = { RCX, RDX, R8, R9 };

enum { GP_COUNT = 6, FP_COUNT = 8, FP_START = 48, SAVE_SIZE = 176 };
enum { EMPTY, GP, SSE, X87, X87_UP, COMPLEX_X87, MEMORY };

typedef struct {
    int part[2];
    int gp, fp;
} Shape;

typedef struct {
    int gp, fp;
    int stack;
    int align;
} Layout;

typedef struct {
    Shape shape;
    int gp, fp;
    int stack;             /* -1 when passed in registers */
} Place;

static void merge(Shape *s, int index, int kind) {
    int prev = s->part[index];
    if (prev == EMPTY || prev == kind)
        s->part[index] = kind;
    else if (prev == MEMORY)
        return;
    else if (prev == GP || kind == GP)
        s->part[index] = GP;
    else
        s->part[index] = MEMORY;   /* mismatched SSE / x87 */
}

static bool invalid_shape(Shape *s) {
    return s->part[0] == MEMORY || s->part[1] == MEMORY ||
           (s->part[1] == X87_UP && s->part[0] != X87);
}

/* Recurse all the way to scalars so a packed record is classified by the
   actual alignment of its contents. Padding contributes no register class. */
static bool classify_at(Shape *s, Type *ty, int offset) {
    if (ty->size <= 0)
        return true;
    if (ty->size > 16 - offset)
        return false;
    if (is_complex(ty)) {
        /* Classify components at their actual offsets. A float complex
           member at byte four straddles two eightbytes even though the
           same value passed on its own fits in one XMM register. */
        return classify_at(s, ty->base, offset) &&
               classify_at(s, ty->base, offset + (int)ty->base->size);
    }
    if (ty->kind == TY_ARRAY) {
        int stride = (int)ty->base->size;
        if (stride <= 0)
            return true;
        /* The GNU SysV ABI repeats the first element's eightbyte classes.
           This matters for arrays of odd-sized packed records, which need
           not be passed like a record with two separate packed fields. */
        Shape elem = {0};
        if (!classify_at(&elem, ty->base, offset))
            return false;
        int first = offset / 8;
        int last = (offset + (int)ty->size - 1) / 8;
        for (int i = first; i <= last; i++) {
            /* At most two eightbytes. Repeat only if the first element
               ends before the second eightbyte starts. */
            int kind = elem.part[8 * i < offset + stride ? i : first];
            if (kind != EMPTY)
                merge(s, i, kind);
        }
        return true;
    }
    if (aggregate(ty)) {
        /* Clean up each nested aggregate before merging it with siblings.
           An inner union classified MEMORY stays so even when an outer
           union overlays both eightbytes with integer fields. */
        Shape fields = {0};
        for (Field *f = ty->fields; f; f = f->next) {
            int pos = offset + (int)f->offset;
            if (!f->bitfield) {
                if (!classify_at(&fields, f->ty, pos))
                    return false;
            } else if (f->bit_width) {
                /* A union alternative is an independent integer value.
                   Struct bit-fields instead merge their occupied bits. */
                if (ty->kind == TY_UNION) {
                    int width = f->bit_width;
                    int natural = width <= 8 ? 1 : width <= 16 ? 2 :
                                  width <= 32 ? 4 : width <= 64 ? 8 : 16;
                    if (pos % natural)
                        return false;
                }
                int last = pos + (f->bit_offset + f->bit_width - 1) / 8;
                merge(&fields, pos / 8, GP);
                if (last / 8 != pos / 8)
                    merge(&fields, last / 8, GP);
            }
        }
        if (invalid_shape(&fields))
            return false;
        for (int i = 0; i < 2; i++)
            if (fields.part[i] != EMPTY)
                merge(s, i, fields.part[i]);
        return true;
    }
    if (offset % ty->size)
        return false;
    if (int128(ty)) {
        /* One argument with two INTEGER eightbytes. assign_place only
           consumes registers when the entire pair fits. */
        merge(s, 0, GP);
        merge(s, 1, GP);
    } else if (ty->kind == TY_LDOUBLE) {
        merge(s, 0, X87);
        merge(s, 1, X87_UP);
    } else {
        merge(s, offset / 8, floating(ty) ? SSE : GP);
    }
    return true;
}

static Shape classify(Type *ty) {
    Shape s = {0};
    if ((integer(ty) && !int128(ty)) || ty->kind == TY_PTR) {
        s.part[0] = GP;
        s.gp = 1;
        return s;
    }
    if (ty->kind == TY_FLOAT || ty->kind == TY_DOUBLE) {
        s.part[0] = SSE;
        s.fp = 1;
        return s;
    }
    /* A bare long double complex is passed on the stack and returned in
       two x87 registers. Wrapping it in a record instead requires sret. */
    if (ty->kind == TY_CLDOUBLE) {
        s.part[0] = COMPLEX_X87;
        return s;
    }
    if (!classify_at(&s, ty, 0) || invalid_shape(&s)) {
        s.part[0] = MEMORY;
        s.part[1] = EMPTY;
    }
    for (int i = 0; i < 2; i++) {
        s.gp += s.part[i] == GP;
        s.fp += s.part[i] == SSE;
    }
    return s;
}

static Shape classify_return(Type *ty, Token *tok) {
    Shape s = classify(ty);
    if (opt.no_x87_ret && (s.part[0] == X87 || s.part[0] == COMPLEX_X87))
        error_tok(tok, "x87 return value disabled by -mno-fp-ret-in-387");
    return s;
}

static int rounded_size(Type *ty) {
    if (ty->size < 0 || ty->size > INT_MAX - 15)
        fatal("invalid or oversized argument type");
    return (int)align_up((size_t)ty->size, 8);
}

static bool in_memory(Shape *s) {
    return s->part[0] == MEMORY || s->part[0] == X87 || s->part[0] == COMPLEX_X87;
}

/* A typedef may change the requested alignment of a variable, but it
   cannot change how the underlying type crosses a function boundary. */
static int stack_alignment(Type *ty) {
    if (int128(ty))
        return 16;
    int align = ty->origin ? ty->origin->align : ty->align;
    return align < 8 ? 8 : align;
}

static int temporary_alignment(Type *ty) {
    int align = stack_alignment(ty);
    return align < ty->align ? ty->align : align;
}

static void assign_place(Layout *layout, Place *p, Type *ty) {
    p->shape = classify(ty);
    Shape *s = &p->shape;
    if (!in_memory(s) && layout->gp + s->gp <= GP_COUNT && layout->fp + s->fp <= FP_COUNT) {
        p->stack = -1;
        p->gp = layout->gp;
        p->fp = layout->fp;
        layout->gp += s->gp;
        layout->fp += s->fp;
    } else {
        int align = stack_alignment(ty);
        int size = rounded_size(ty);
        size_t pos = align_up((size_t)layout->stack, (size_t)align);
        if (pos + (size_t)size > INT_MAX - 16)
            fatal("stack argument area too large");
        p->stack = (int)pos;
        layout->stack = p->stack + size;
        if (layout->align < align)
            layout->align = align;
    }
}

/* Load and store odd-sized aggregate tails exactly. An eight-byte load of
   a three-byte record could touch an unmapped page past the object. */
static bool usual_width(int n) {
    return n == 1 || n == 2 || n == 4 || n == 8;
}

/* Microsoft x64 assigns one register or stack slot per argument. Every
   other size travels by a pointer to a caller-owned copy, including
   ELF long double. GNU __int128 has a special XMM0 return convention. */
static bool ms_reference(Type *ty) {
    return ty->size > 0 && !usual_width((int)ty->size);
}

static bool ms_sret(Type *ty) {
    return ms_reference(ty) && !int128(ty);
}

static void load_piece(CG *g, int dst, int base, int disp, int n) {
    if (usual_width(n)) {
        load(g, dst, base, disp, n, true);
        return;
    }
    int part = n >= 4 ? 4 : 2;
    load_piece(g, dst, base, disp + part, n - part);
    shift(g, X_SHL, dst, 8 * part, true);
    load(g, R10, base, disp, part, true);
    alu(g, X_OR, dst, R10, true);
}

/* Source may be clobbered. Each incoming register is consumed once. */
static void store_piece(CG *g, int disp, int src, int n) {
    while (!usual_width(n)) {
        int part = n >= 4 ? 4 : 2;
        store(g, RBP, disp, src, part);
        shift(g, X_SHR, src, 8 * part, true);
        disp += part;
        n -= part;
    }
    store(g, RBP, disp, src, n);
}

static int part_size(Type *ty, int part) {
    int n = (int)ty->size - part * 8;
    return n < 8 ? n : 8;
}

static void from_regs(CG *g, Place *p, Type *ty, int dest, const int *regs) {
    int gp = p->gp;
    int fp = p->fp;
    for (int i = 0; i < 2; i++) {
        int disp = -dest + 8 * i;
        int n = part_size(ty, i);
        if (p->shape.part[i] == GP)
            store_piece(g, disp, regs[gp++], n);
        else if (p->shape.part[i] == SSE)
            xmm_store(g, RBP, disp, fp++, n < 8 ? 4 : 8);
    }
}

static void to_regs(CG *g, Place *p, Type *ty, int base, int offset, const int *regs) {
    int gp = p->gp;
    int fp = p->fp;
    for (int i = 0; i < 2; i++) {
        int disp = offset + 8 * i;
        int n = part_size(ty, i);
        if (p->shape.part[i] == GP)
            load_piece(g, regs[gp++], base, disp, n);
        else if (p->shape.part[i] == SSE)
            xmm_load(g, fp++, base, disp, n < 8 ? 4 : 8);
    }
}

static void remember_va_stack(CG *g, int offset) {
    if (g->incoming) {
        /* Cache the overflow pointer before R10 becomes scratch. Reloading
           the saved CFA in the body would look like an epilogue to ORC. */
        g->va_stack = slot(g, 8, 8);
        lea(g, RAX, R10, offset);
        store(g, RBP, -g->va_stack, RAX, 8);
    } else {
        g->va_stack = 16 + offset;
    }
}

static void save_unnamed(CG *g, Layout *layout) {
    g->va_gp = layout->gp;
    g->va_fp = layout->fp;
    remember_va_stack(g, layout->stack);
    g->va_area = slot(g, opt.no_simd ? FP_START : SAVE_SIZE, opt.no_simd ? sysv_boundary() : 16);
    for (int i = layout->gp; i < GP_COUNT; i++)
        store(g, RBP, -g->va_area + 8 * i, gp_args[i], 8);
    for (int i = layout->fp; !opt.no_simd && i < FP_COUNT; i++)
        xmm_store(g, RBP, -g->va_area + FP_START + 16 * i, i, 16);
}

static void narrow_float(CG *g, int xmm, int offset) {
    /* Old-style definitions can declare a float parameter passed as double. */
    emit(g, 0xf2);
    rr(g, 0x0f5a, false, xmm, xmm);
    xmm_store(g, RBP, -offset, xmm, 4);
}

/* The ABI only promises the low bytes of narrow parameters. Normalize
   them while moving to the register assigned to this local. */
static void promote_param(CG *g, Var *v, int src) {
    Type *ty = v->ty;
    int dst = v->reg;
    if (ty->size == 8)
        mov(g, dst, src);
    else if (ty->size == 4)
        rr(g, ty->is_unsigned ? 0x8b : 0x63, !ty->is_unsigned, dst, src);
    else if (ty->size == 2)
        rr(g, ty->is_unsigned ? 0x0fb7 : 0x0fbf, !ty->is_unsigned, dst, src);
    else
        rr(g, ty->is_unsigned ? 0x0fb6 : 0x0fbe, !ty->is_unsigned, dst, src);
}

static void stack_param(CG *g, Param *a, int base, int pos) {
    Var *v = a->var;
    if (v->reg) {
        load(g, v->reg, base, pos, (int)v->ty->size, v->ty->is_unsigned);
    } else if (a->ty->kind == TY_DOUBLE && v->ty->kind == TY_FLOAT) {
        xmm_load(g, 0, base, pos, 8);
        narrow_float(g, 0, v->offset);
    } else if (usual_width((int)v->ty->size)) {
        int width = (int)v->ty->size;
        load(g, RAX, base, pos, width, true);
        store(g, RBP, -v->offset, RAX, width);
    } else {
        lea(g, RSI, base, pos);
        lea(g, RDI, RBP, -v->offset);
        gen_copy(g, (int)v->ty->size);
    }
}

/* All register parameters have writable homes above the return address.
   Fill these first so copying large records cannot damage later arguments.
   Variadic callers duplicate floats in the corresponding GP register. */
static void ms_params(CG *g, Type *fn) {
    int base = g->incoming ? R10 : RBP;
    int homes = g->incoming ? 0 : 16;
    if (ms_sret(fn->base)) {
        g->sret = slot(g, 8, 8);
        store(g, RBP, -g->sret, RCX, 8);
    }
    int i = g->sret != 0;
    for (Param *a = fn->params; a; a = a->next, i++) {
        if (i >= 4)
            continue;
        if (a->ty->kind == TY_FLOAT || a->ty->kind == TY_DOUBLE) {
            if (opt.no_simd)
                error_tok(a->name, "ms_abi floating parameter requires SSE");
            xmm_store(g, base, homes + 8 * i, i, (int)a->ty->size);
        } else {
            store(g, base, homes + 8 * i, ms_args[i], 8);
        }
    }
    if (g->fn->uses_va) {
        remember_va_stack(g, 8 * i);
        for (; i < 4; i++)
            store(g, base, homes + 8 * i, ms_args[i], 8);
    }
    i = g->sret != 0;
    for (Param *a = fn->params; a; a = a->next, i++) {
        if (!a->var || !a->ty->size)
            continue;
        if (ms_reference(a->ty)) {
            load(g, RSI, base, homes + 8 * i, 8, true);
            lea(g, RDI, RBP, -a->var->offset);
            gen_copy(g, (int)a->ty->size);
        } else {
            stack_param(g, a, base, homes + 8 * i);
        }
    }
}

void gen_params(CG *g) {
    Type *fn = g->fn->var->ty;
    if (fn->ms_abi) {
        ms_params(g, fn);
        return;
    }
    Shape ret = classify_return(fn->base, g->fn->var->tok);
    Layout layout = {0};
    if (ret.part[0] == MEMORY) {
        g->sret = slot(g, 8, 8);
        store(g, RBP, -g->sret, RDI, 8);
        layout.gp = 1;
    }

    /* Home all live registers first. Stack copies may use rep movsb, which
       clobbers incoming argument registers rdi, rsi, rcx. */
    for (Param *a = fn->params; a; a = a->next) {
        Place place;
        assign_place(&layout, &place, a->ty);
        if (!a->var || place.stack >= 0)
            continue;
        Var *v = a->var;
        if (v->reg)
            promote_param(g, v, gp_args[place.gp]);
        else if (a->ty->kind == TY_DOUBLE && v->ty->kind == TY_FLOAT)
            narrow_float(g, place.fp, v->offset);
        else
            from_regs(g, &place, v->ty, v->offset, gp_args);
    }
    if (g->fn->uses_va)
        save_unnamed(g, &layout);

    if (!layout.stack)
        return;
    Layout again = {0};
    again.gp = g->sret != 0;
    /* R10 is only promoted in leaves with at most five scalar parameters,
       so it still holds the original CFA when there are stack arguments. */
    int base = g->incoming ? R10 : RBP;
    for (Param *a = fn->params; a; a = a->next) {
        Place place;
        assign_place(&again, &place, a->ty);
        if (!a->var || place.stack < 0)
            continue;
        stack_param(g, a, base, (g->incoming ? 0 : 16) + place.stack);
    }
}

void return_value(CG *g, Node *value) {
    if (value) {
        gen_expr(g, value);
        Type *ty = g->fn->var->ty->base;
        if (g->fn->var->ty->ms_abi) {
            if (ty->kind == TY_LDOUBLE) {
                load(g, RAX, RBP, -g->sret, 8, true);
                gen_store(g, ty, RAX, 0);
                return;
            }
            if (indirect_value(ty) && !g->sret) {
                if (int128(ty)) {
                    if (opt.no_simd)
                        error_tok(value->tok, "ms_abi __int128 return requires SSE");
                    xmm_load(g, 0, RAX, 0, 16);
                } else if (ty->size)
                    load(g, RAX, RAX, 0, (int)ty->size, true);
                return;
            }
        }
        if (indirect_value(ty)) {
            if (g->sret) {
                mov(g, RSI, RAX);
                load(g, RDI, RBP, -g->sret, 8, true);
                gen_copy(g, (int)ty->size);
                load(g, RAX, RBP, -g->sret, 8, true);
            } else {
                Place result = {0};
                result.shape = classify(ty);
                if (result.shape.part[0] == COMPLEX_X87) {
                    /* Load imaginary first, leaving real at ST(0). */
                    rm(g, 0xdb, false, 5, RAX, 16);
                    rm(g, 0xdb, false, 5, RAX, 0);
                } else if (result.shape.part[0] == X87)
                    rm(g, 0xdb, false, 5, RAX, 0);  /* fldt */
                else {
                    mov(g, R11, RAX);
                    to_regs(g, &result, ty, R11, 0, gp_results);
                }
            }
        }
    }
}

/* Finish calls in three passes: evaluate arguments whose computation can
   clobber registers, pack the outgoing stack, then fill argument registers.
   Constants, addresses and ordinary local reads need no spill. Keeping all
   staged values rbp-relative allows nested calls and alloca in arguments. */
typedef struct {
    Node *expr;
    Place pos;
    Var *address;
    int source;            /* local or staging slot */
} Argument;

static Var *simple_address(Node *n) {
    while (n->kind == N_CAST && n->ty->kind == TY_PTR)
        n = n->lhs;
    if (n->kind == N_ADDR)
        n = n->lhs;
    else if (n->ty->kind != TY_FUNC && n->ty->kind != TY_ARRAY)
        return NULL;
    return n->kind == N_VAR && !n->var->is_vla && !n->var->reg ? n->var : NULL;
}

static bool simple_local(Node *n) {
    return n->kind == N_VAR && !n->var->sym && !n->var->is_vla &&
           !n->ty->is_volatile && !n->ty->is_atomic;
}

static bool simple_arg(Argument *a, Node *n) {
    a->expr = n;
    a->address = simple_address(n);
    if (a->address || n->kind == N_INT)
        return true;
    if (simple_local(n)) {
        a->source = n->var->offset;
        return true;
    }
    return false;
}

static void stage(CG *g, Argument *a, bool ms) {
    Node *n = a->expr;
    Type *ty = n->ty;
    a->source = slot(g, rounded_size(ty), int128(ty) || (ms && ms_reference(ty)) ? 16 : 8);
    gen_expr(g, n);
    if (indirect_value(ty)) {
        mov(g, RSI, RAX);
        lea(g, RDI, RBP, -a->source);
        gen_copy(g, (int)ty->size);
    } else {
        gen_store(g, ty, RBP, -a->source);
    }
}

static void argument_constant(CG *g, int reg, int64_t value) {
    if (value)
        imm(g, reg, value);
    else
        alu(g, X_XOR, reg, reg, false);
}

static void load_arg(CG *g, Argument *a, int dst) {
    if (a->address) {
        if (a->address->sym)
            address_symbol(g, dst, a->address->sym);
        else
            lea(g, dst, RBP, -a->address->offset);
    } else if (a->expr->kind == N_INT) {
        argument_constant(g, dst, a->expr->val);
    } else if (a->expr->kind == N_VAR && a->expr->var->reg) {
        mov(g, dst, a->expr->var->reg);
    } else {
        Type *ty = a->expr->ty;
        load(g, dst, RBP, -a->source, (int)ty->size, ty->is_unsigned);
    }
}

static void send_stack(CG *g, Argument *a) {
    int pos = a->pos.stack;
    Type *ty = a->expr->ty;
    if (int128(ty) && a->expr->kind == N_INT) {
        argument_constant(g, RAX, a->expr->val);
        store(g, RSP, pos, RAX, 8);
        argument_constant(g, RAX, (int64_t)a->expr->hi);
        store(g, RSP, pos + 8, RAX, 8);
    } else if (indirect_value(ty) || ty->kind == TY_LDOUBLE) {
        lea(g, RSI, RBP, -a->source);
        lea(g, RDI, RSP, pos);
        gen_copy(g, (int)ty->size);
    } else {
        load_arg(g, a, RAX);
        store(g, RSP, pos, RAX, 8);
    }
}

static void send_registers(CG *g, Argument *a) {
    Type *ty = a->expr->ty;
    if (int128(ty) && a->expr->kind == N_INT) {
        argument_constant(g, gp_args[a->pos.gp], a->expr->val);
        argument_constant(g, gp_args[a->pos.gp + 1], (int64_t)a->expr->hi);
    } else if (indirect_value(ty))
        to_regs(g, &a->pos, ty, RBP, -a->source, gp_args);
    else if (floating(ty))
        xmm_load(g, a->pos.fp, RBP, -a->source, (int)ty->size);
    else
        load_arg(g, a, gp_args[a->pos.gp]);
}

static void ms_argument(CG *g, Argument *a, int i, bool duplicate) {
    Type *ty = a->expr->ty;
    if (!ty->size)
        return;
    int dst = i < 4 ? ms_args[i] : RAX;
    if (ms_reference(ty)) {
        lea(g, dst, RBP, -a->source);
    } else if (i < 4 && floating(ty)) {
        if (opt.no_simd)
            error_tok(a->expr->tok, "ms_abi floating argument requires SSE");
        xmm_load(g, i, RBP, -a->source, (int)ty->size);
        if (duplicate)
            load_arg(g, a, dst);
    } else {
        load_arg(g, a, dst);
    }
    if (i >= 4)
        store(g, RSP, i * 8, RAX, 8);
}

/* An array member of a non-lvalue struct may decay to a pointer retained
   even by a scalar-valued call. Protect its storage until full expr end. */
static int result_slot(CG *g, Type *ty) {
    int dest = slot(g, rounded_size(ty), temporary_alignment(ty));
    g->live = dest;
    return dest;
}

void gen_call(CG *g, Node *n) {
    Type *ret = n->ty;
    Type *ft = n->lhs->ty->base;
    bool ms = ft->ms_abi;
    Place result = {0};
    if (!ms)
        result.shape = classify_return(ret, n->tok);
    bool hidden = ms ? ms_sret(ret) : result.shape.part[0] == MEMORY;
    int dest = indirect_value(ret) || hidden ? result_slot(g, ret) : 0;
    int mark = g->used;
    Layout layout = {0};
    layout.gp = hidden;
    layout.align = ms ? 16 : sysv_boundary();

    Var *fn = simple_address(n->lhs);
    Symbol *direct = fn && fn->ty->kind == TY_FUNC ? fn->sym : NULL;
    /* A local callback already lives in a stable frame slot or a
       callee-saved register. Only computed targets need another slot. */
    Var *callback = simple_local(n->lhs) ? n->lhs->var : NULL;
    int indirect = callback ? callback->offset : 0;
    if (!direct && !callback) {
        gen_expr(g, n->lhs);
        indirect = slot(g, 8, 8);
        store(g, RBP, -indirect, RAX, 8);
    }

    int count = 0;
    for (Node *a = n->rhs; a; a = a->next)
        count++;
    if (ms) {
        /* Four home slots are mandatory even for a zero-argument call. */
        if (count > (INT_MAX - 16) / 8 - 1)
            error_tok(n->tok, "stack argument area too large");
        int slots = count + hidden;
        layout.stack = slots < 4 ? 32 : 8 * slots;
    }
    Argument small[8];
    Argument *args = count <= 8 ? small : ARRAY(Argument, count);
    Argument *pending = NULL;
    int i = 0;
    for (Node *a = n->rhs; a; a = a->next) {
        Argument *arg = &args[i++];
        if (!ms)
            assign_place(&layout, &arg->pos, a->ty);
        if (!simple_arg(arg, a) || (ms && ms_reference(a->ty))) {
            if (pending)
                stage(g, pending, ms);
            pending = arg;
        }
    }

    /* In a register-only call the last computed scalar can go straight to
       its final register. The remaining simple loads cannot overwrite it. */
    if (pending) {
        Type *ty = pending->expr->ty;
        if (layout.stack || indirect_value(ty)) {
            stage(g, pending, ms);
            pending = NULL;
        } else {
            gen_expr(g, pending->expr);
            if (!floating(ty))
                mov(g, gp_args[pending->pos.gp], RAX);
            else if (pending->pos.fp)
                rr(g, 0x0f28, false, pending->pos.fp, 0); /* movaps */
        }
    }
    int stack = (int)align_up((size_t)layout.stack, sysv_boundary());
    int saved = 0;
    if (layout.align > sysv_boundary()) {
        saved = slot(g, 8, 8);
        store(g, RBP, -saved, RSP, 8);
        /* Align the outgoing area without starting another frame. */
        lea(g, RAX, RSP, -stack);
        alui(g, X_AND, RAX, -layout.align, true);
        mov(g, RSP, RAX);
    } else if (stack) {
        alui(g, X_SUB, RSP, stack, true);
    }
    if (ms) {
        for (int j = 0; j < count; j++)
            ms_argument(g, &args[j], j + hidden, ft->variadic || ft->oldstyle);
    } else if (stack) {
        for (int j = 0; j < count; j++)
            if (args[j].pos.stack >= 0)
                send_stack(g, &args[j]);
    }
    for (int j = 0; !ms && j < count; j++)
        if (&args[j] != pending && args[j].pos.stack < 0)
            send_registers(g, &args[j]);

    if (hidden)
        lea(g, ms ? RCX : RDI, RBP, -dest);
    /* A caller and callee built without SIMD both omit the variadic
       SSE register save area, so the vector argument count is unused. */
    if (!ms && (ft->variadic || ft->oldstyle) && !(opt.skip_rax && opt.no_simd))
        argument_constant(g, RAX, layout.fp);
    if (n == g->tail.call) {
        /* All arguments now reside in volatile registers. The single
           epilogue restores callee-saves before jumping to the sibling. */
        if (!direct || ms || stack || hidden)
            fatal("internal error: invalid sibling call layout");
        if (g->tail.loop)
            jmp(g, &g->repeat);
        g->used = mark;
        return;
    }
    if (direct) {
        call_symbol(g, direct);
        if (direct->is_noreturn) {
            g->used = mark;
            stop_flow(g);
            return;
        }
    } else if (opt.indirect_register || indirect_mode(g->fn->var) >= THUNK_EXTERN) {
        /* Preserve AL (SSE argument count) and all six GP arguments. */
        if (callback && callback->reg)
            mov(g, R11, callback->reg);
        else
            load(g, R11, RBP, -indirect, 8, true);
        indirect_branch(g, true);
    } else if (callback && callback->reg) {
        rr(g, 0xff, false, 2, callback->reg);
    } else {
        rm(g, 0xff, false, 2, RBP, -indirect); /* call *slot */
    }
    if (saved)
        load(g, RSP, RBP, -saved, 8, true);
    else if (stack)
        alui(g, X_ADD, RSP, stack, true);

    if (ms && ret->kind == TY_LDOUBLE) {
        rm(g, 0xdb, false, 5, RBP, -dest); /* fldt */
    } else if (ms && indirect_value(ret)) {
        if (int128(ret)) {
            if (opt.no_simd)
                error_tok(n->tok, "ms_abi __int128 return requires SSE");
            xmm_store(g, RBP, -dest, 0, 16);
        } else if (!hidden && ret->size)
            store(g, RBP, -dest, RAX, (int)ret->size);
        lea(g, RAX, RBP, -dest);
    } else if (indirect_value(ret)) {
        if (result.shape.part[0] == COMPLEX_X87) {
            rm(g, 0xdb, false, 7, RBP, -dest);      /* fstpt real */
            rm(g, 0xdb, false, 7, RBP, -dest + 16); /* fstpt imaginary */
        } else if (result.shape.part[0] == X87)
            rm(g, 0xdb, false, 7, RBP, -dest); /* fstpt */
        else if (result.shape.part[0] != MEMORY)
            from_regs(g, &result, ret, dest, gp_results);
        lea(g, RAX, RBP, -dest);
    } else if (ret->kind == TY_BOOL) {
        /* Only AL, not the rest of RAX, is defined by a _Bool return. */
        rr(g, 0x0fb6, false, RAX, RAX);
    } else if (integer(ret)) {
        normalize(g, ret);
    }
    g->used = mark;
}

/* va_list stores byte offsets in two save areas plus a pointer to the next
   overflow argument. The register counters are committed together only
   after checking both banks. A split aggregate may need gathering from
   separate banks, or from two 16-byte-spaced SSE save slots. */
static void check_bank(CG *g, int dst, int offset, int limit, Jump *overflow) {
    load(g, dst, R10, offset, 4, true);
    alui(g, X_CMP, dst, limit, false);
    jcc(g, CC_A, overflow);
}

static void take_bank(CG *g, int dst, int offset, int size) {
    lea(g, RCX, dst, size);
    store(g, R10, offset, RCX, 4);
    alu(g, X_ADD, dst, RDX, true);
}

static void va_registers(CG *g, Shape *s, Type *ty, Jump *overflow) {
    if (s->gp)
        check_bank(g, R8, 0, FP_START - 8 * s->gp, overflow);
    if (s->fp)
        check_bank(g, R9, 4, SAVE_SIZE - 16 * s->fp, overflow);

    load(g, RDX, R10, 16, 8, true);
    if (s->gp)
        take_bank(g, R8, 0, 8 * s->gp);
    if (s->fp)
        take_bank(g, R9, 4, 16 * s->fp);

    if (!indirect_value(ty)) {
        mov(g, RAX, s->gp ? R8 : R9);
        return;
    }
    int dest = result_slot(g, ty);
    int gp = 0, fp = 0;
    for (int i = 0; i < 2; i++) {
        if (s->part[i] == GP)
            load(g, RAX, R8, 8 * gp++, 8, true);
        else if (s->part[i] == SSE)
            load(g, RAX, R9, 16 * fp++, 8, true);
        else
            continue;
        store(g, RBP, -dest + i * 8, RAX, 8);
    }
    lea(g, RAX, RBP, -dest);
}

static void va_next(CG *g, Type *ty) {
    Shape shape = classify(ty);
    Jump overflow = {0}, done = {0};
    mov(g, R10, RAX);
    if (!in_memory(&shape)) {
        va_registers(g, &shape, ty, &overflow);
        jmp(g, &done);
        bind_jump(g, &overflow);
    }
    load(g, RAX, R10, 8, 8, true);
    int align = stack_alignment(ty);
    if (align > 8) {
        alui(g, X_ADD, RAX, align - 1, true);
        alui(g, X_AND, RAX, -align, true);
    }
    lea(g, RCX, RAX, rounded_size(ty));
    store(g, R10, 8, RCX, 8);
    bind_jump(g, &done);
    if (!indirect_value(ty))
        gen_load(g, ty);
}

/* MS va_list is a pointer into the contiguous GP homes and stack slots.
   va_arg advances by one slot even when the slot itself holds a pointer. */
static void ms_va(CG *g, Node *n) {
    if (n->kind == N_VA_START) {
        if (g->incoming)
            load(g, RDX, RBP, -g->va_stack, 8, true);
        else
            lea(g, RDX, RBP, g->va_stack);
        store(g, RAX, 0, RDX, 8);
    } else if (n->kind == N_VA_COPY) {
        int mark = g->used;
        int dst = slot(g, 8, 8);
        store(g, RBP, -dst, RAX, 8);
        gen_expr(g, n->rhs);
        load(g, RDX, RBP, -dst, 8, true);
        store(g, RDX, 0, RAX, 8);
        g->used = mark;
    } else if (n->kind == N_VA_ARG) {
        mov(g, RDX, RAX);
        load(g, RAX, RDX, 0, 8, true);
        lea(g, RCX, RAX, 8);
        store(g, RDX, 0, RCX, 8);
        if (ms_reference(n->ty))
            load(g, RAX, RAX, 0, 8, true);
        gen_load(g, n->ty);
    }
}

void gen_va(CG *g, Node *n) {
    gen_expr(g, n->lhs);
    if (n->lhs->ty->base->kind == TY_PTR) {
        ms_va(g, n);
        return;
    }
    if (n->kind == N_VA_START) {
        imm(g, RDX, ((int64_t)(FP_START + 16 * g->va_fp) << 32) | (8 * g->va_gp));
        store(g, RAX, 0, RDX, 8);
        if (g->incoming)
            load(g, RDX, RBP, -g->va_stack, 8, true);
        else
            lea(g, RDX, RBP, g->va_stack);
        store(g, RAX, 8, RDX, 8);
        lea(g, RDX, RBP, -g->va_area);
        store(g, RAX, 16, RDX, 8);
    } else if (n->kind == N_VA_COPY) {
        int mark = g->used;
        int dst = slot(g, 8, 8);
        store(g, RBP, -dst, RAX, 8);
        gen_expr(g, n->rhs);
        mov(g, RSI, RAX);
        load(g, RDI, RBP, -dst, 8, true);
        gen_copy(g, 24);
        g->used = mark;
    } else if (n->kind == N_VA_ARG) {
        va_next(g, n->ty);
    }
    /* va_end evaluates its operand but has no additional work on SysV. */
}
