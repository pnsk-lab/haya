#include "i386.h"

/* A direct operand must remain valid across arbitrary code generation.
   In particular, a pointer in a local variable is not a direct operand.
   An array in that same frame slot has a stable address. */
const char *i_memory(Node *n, int extra) {
    if (n->ty->is_atomic)
        return NULL;
    uint32_t off = extra;
    for (;;) {
        while (n->kind == N_MEMBER) {
            if (n->field->bitfield)
                return NULL;
            off += (uint32_t)n->field->offset;
            n = n->lhs;
        }
        if (n->kind != N_DEREF)
            break;
        Node *p = n->lhs;
        for (;;) {
            if ((p->kind == N_ADD || p->kind == N_SUB) && p->rhs->kind == N_INT) {
                uint32_t delta = (uint32_t)p->rhs->val;
                off += p->kind == N_ADD ? delta : -delta;
                p = p->lhs;
            } else if (p->kind == N_CAST && p->lhs->ty->kind == TY_PTR) {
                p = p->lhs;
            } else {
                break;
            }
        }
        if (p->kind != N_ADDR && !(p->kind == N_CAST && p->lhs->ty->kind == TY_ARRAY))
            return NULL;
        n = p->lhs;
    }
    if (n->kind != N_VAR || n->var->is_vla || n->var->reg || n->ty->is_atomic)
        return NULL;
    Var *v = n->var;
    if (!v->sym)
        return i_frame((int32_t)(off - v->offset));
    if (opt.i386_pic)
        return NULL; /* needs the GOT base, so this is a dynamic operand */
    const char *name = i_symbol(v->sym);
    return off ? format("%s%+d", name, (int32_t)off) : name;
}

static const char *offset(const char *mem, int extra) {
    if (!extra)
        return mem;
    return format(*mem == '(' ? "%d%s" : "%d+%s", extra, mem);
}

static void address(I386 *g, const char *mem, const char *dst) {
    if (strchr(mem, '('))
        i_emit(g, "\tleal %s, %s\n", mem, dst);
    else
        i_emit(g, "\tmovl $%s, %s\n", mem, dst);
}

/* Fold an indexed subscript into the memory instruction when a frame or
   global array provides the static part of the address. */
static const char *indexed(I386 *g, Node *p, int disp) {
    if (p->kind != N_ADD)
        return NULL;
    Node *base = p->lhs, *index = p->rhs;
    if (base->kind != N_ADDR &&
        !(base->kind == N_CAST && base->lhs->ty->kind == TY_ARRAY))
        return NULL;
    const char *mem = i_memory(base->lhs, disp);
    if (!mem)
        return NULL;
    int scale = 1;
    if (index->kind == N_MUL && index->rhs->kind == N_INT) {
        int64_t factor = index->rhs->val;
        if (factor == 2 || factor == 4 || factor == 8) {
            scale = (int)factor;
            index = index->lhs;
        }
    }
    i_expr(g, index);
    const char *bp = strchr(mem, '(');
    if (bp)
        return format("%s(%%ebp,%%eax,%d)", copystr(mem, (size_t)(bp - mem)), scale);
    return format("%s(,%%eax,%d)", mem, scale);
}

/* Evaluate a dynamic base exactly once and leave it in EAX. This operand
   is consumed immediately, unlike the result of i_memory. */
static const char *dynamic(I386 *g, Node *n) {
    uint32_t off = 0;
    while (n->kind == N_MEMBER) {
        off += (uint32_t)n->field->offset;
        n = n->lhs;
    }
    if (n->kind == N_DEREF) {
        Node *p = n->lhs;
        if (p->kind == N_ADD && p->rhs->kind == N_INT) {
            off += (uint32_t)p->rhs->val;
            p = p->lhs;
        }
        const char *mem = indexed(g, p, (int32_t)off);
        if (mem)
            return mem;
        i_expr(g, p);
    } else if (n->kind == N_VAR && n->var->is_vla) {
        i_emit(g, "\tmovl %s, %%eax\n", i_frame(-n->var->offset));
    } else if (n->kind == N_COMPOUND) {
        i_discard(g, n->lhs);
        i_addr(g, n->rhs);
    } else if (n->kind == N_VAR && n->var->sym && opt.i386_pic) {
        Symbol *s = n->var->sym;
        i_pic_addr(g, i_symbol(s), s->local || symbol_hidden(s));
    } else if (n->kind == N_VAR) {
        error_tok(n->tok, "unsupported address on i386");
    } else if (aggregate(n->ty)) {
        i_expr(g, n);
    } else {
        error_tok(n->tok, "expected an addressable expression");
    }
    return off ? format("%d(%%eax)", (int32_t)off) : "(%eax)";
}

void i_addr(I386 *g, Node *n) {
    const char *mem = i_memory(n, 0);
    if (!mem)
        mem = dynamic(g, n);
    if (strcmp(mem, "(%eax)"))
        address(g, mem, "%eax");
}

static const char *suffix(int size) {
    return size == 1 ? "b" : size == 2 ? "w" : "l";
}

static const char *acc(int size) {
    return size == 1 ? "%al" : size == 2 ? "%ax" : "%eax";
}

void i_load(I386 *g, Type *ty, const char *mem) {
    if (!scalar(ty)) {
        if (strcmp(mem, "(%eax)"))
            address(g, mem, "%eax");
        return;
    }
    if (floating(ty) || is_complex(ty) || int128(ty) || ty->is_atomic ||
        (ty->size != 1 && ty->size != 2 && ty->size != 4 && ty->size != 8))
        fatal("unsupported i386 load of %s", type_name(ty));
    if (ty->size <= 2) {
        i_emit(g, "\tmov%s%sl %s, %%eax\n", ty->is_unsigned ? "z" : "s",
               suffix((int)ty->size), mem);
    } else if (ty->size == 4) {
        i_emit(g, "\tmovl %s, %%eax\n", mem);
    } else {
        if (strstr(mem, "%edx") && strstr(mem, "%eax")) {
            address(g, mem, "%ecx");
            mem = "(%ecx)";
        }
        const char *hi = offset(mem, 4);
        if (strstr(mem, "%edx"))
            i_emit(g, "\tmovl %s, %%eax\n\tmovl %s, %%edx\n", mem, hi);
        else
            i_emit(g, "\tmovl %s, %%edx\n\tmovl %s, %%eax\n", hi, mem);
    }
}

/* ECX is a count, EDI the start of the destination. In .code16gcc string
   instructions need an explicit address-size override for 32-bit pointers. */
static void memory_block(I386 *g, const char *mem, int size, bool clear, bool result) {
    if (!clear && (size == 1 || size == 2 || size == 4 || size == 8) &&
        !strstr(mem, "%edx")) {
        const char *d = size == 1 ? "%dl" : size == 2 ? "%dx" : "%edx";
        i_emit(g, "\tmov%s (%%eax), %s\n\tmov%s %s, %s\n", suffix(size), d, suffix(size), d, mem);
        if (size == 8)
            i_emit(g, "\tmovl 4(%%eax), %%edx\n\tmovl %%edx, %s\n", offset(mem, 4));
        if (result)
            address(g, mem, "%eax");
        return;
    }
    g->saves |= I_DI;
    address(g, mem, "%edi");
    if (clear) {
        i_emit(g, "\txorl %%eax, %%eax\n");
    } else {
        g->saves |= I_SI;
        i_emit(g, "\tmovl %%eax, %%esi\n");
        if (result)
            i_emit(g, "\tmovl %%edi, %%eax\n");
    }
    i_emit(g, "\tmovl $%d, %%ecx\n\t%srep %sb\n", size,
           opt.x86_bits == 16 ? "addr32 " : "", clear ? "stos" : "movs");
}

void i_store(I386 *g, Type *ty, const char *mem) {
    if (aggregate(ty)) {
        memory_block(g, mem, (int)ty->size, false, true);
        return;
    }
    if (floating(ty) || is_complex(ty) || int128(ty) || ty->is_atomic ||
        (ty->size != 1 && ty->size != 2 && ty->size != 4 && ty->size != 8))
        fatal("unsupported i386 store of %s", type_name(ty));
    int size = (int)ty->size;
    i_emit(g, "\tmov%s %s, %s\n", suffix(size), acc(size), mem);
    if (size == 8)
        i_emit(g, "\tmovl %%edx, %s\n", offset(mem, 4));
}

/* Bits 0..31 live in EAX. Only the register containing the sign bit
   requires explicit narrowing. */
static void narrow(I386 *g, Field *f) {
    int w = f->bit_width;
    const char *r = w > 32 ? "%edx" : "%eax";
    int bits = w > 32 ? w - 32 : w;
    if (bits < 32) {
        if (f->ty->is_unsigned)
            i_emit(g, "\tandl $%u, %s\n", (1U << bits) - 1, r);
        else
            i_emit(g, "\tshll $%d, %s\n\tsarl $%d, %s\n", 32-bits, r, 32-bits, r);
    }
    if (w <= 32 && f->ty->size == 8)
        i_emit(g, f->ty->is_unsigned ? "\txorl %%edx, %%edx\n" : "\tcltd\n");
}

/* Read exactly the occupied bytes. Even an unaligned 64-bit field
   spanning nine bytes may end at a page boundary. */
static void bits_read(I386 *g, Field *f, const char *mem) {
    int low = f->bit_offset;
    if (!low && (f->bit_width == 8 || f->bit_width == 16)) {
        i_emit(g, "\tmov%s%sl %s, %%eax\n", f->ty->is_unsigned ? "z" : "s",
               suffix(f->bit_width / 8), mem);
        if (f->ty->size == 8)
            i_emit(g, f->ty->is_unsigned ? "\txorl %%edx, %%edx\n" : "\tcltd\n");
        return;
    }
    int bytes = (low + f->bit_width + 7) / 8;
    if (bytes > 4) {
        i_emit(g, "\tmovl %s, %%eax\n", mem);
        mem = offset(mem, 4);
    }
    const char *r = bytes > 4 ? "%edx" : "%eax";
    int part = bytes > 4 ? bytes - 4 : bytes;
    i_emit(g, "\t%s %s, %s\n", part >= 4 ? "movl" : part >= 2 ? "movzwl" : "movzbl", mem, r);
    if (part == 3)
        i_emit(g, "\tmovzbl %s, %%ecx\n\tshll $16, %%ecx\n\torl %%ecx, %s\n", offset(mem, 2), r);
    if (low) {
        if (bytes > 4)
            i_emit(g, "\tshrdl $%d, %%edx, %%eax\n", low);
        i_emit(g, "\tshrl $%d, %s\n", low, r);
    }
    if (bytes == 9)
        i_emit(g, "\tmovzbl %s, %%ecx\n\tshll $%d, %%ecx\n\torl %%ecx, %%edx\n",
               offset(mem, 4), 32-low);
    narrow(g, f);
}

/* Insert complete chunks directly. Partial first and last bytes preserve
   their neighbours. Leave the converted field value in EDX:EAX. */
static void bits_write(I386 *g, Field *f, const char *mem, bool result) {
    int low = f->bit_offset;
    int left = f->bit_width;
    for (int off = 0; left;) {
        int take = low || left < 8 ? (left < 8-low ? left : 8-low) :
                   left >= 32 ? 32 : left >= 16 ? 16 : 8;
        int src = f->bit_width - left;
        i_emit(g, "\tmovl %s, %%ecx\n", src < 32 ? "%eax" : "%edx");
        if (src < 32 && src + take > 32)
            i_emit(g, "\tshrdl $%d, %%edx, %%ecx\n", src);
        else if (src & 31)
            i_emit(g, "\tshrl $%d, %%ecx\n", src & 31);
        if (low)
            i_emit(g, "\tshlb $%d, %%cl\n", low);
        const char *dst = offset(mem, off);
        if (take < 8) {
            unsigned mask = ((1U << take) - 1) << low;
            g->saves |= I_BX;
            i_emit(g, "\tandb $%u, %%cl\n\tmovb %s, %%bl\n\tandb $%u, %%bl\n\torb %%bl, %%cl\n",
                   mask, dst, 255-mask);
        }
        int count = (take + 7) / 8;
        i_emit(g, "\tmov%s %s, %s\n", suffix(count),
               take <= 8 ? "%cl" : take == 16 ? "%cx" : "%ecx", dst);
        off += count;
        low = 0;
        left -= take;
    }
    if (result)
        narrow(g, f);
}

static Field *bits(Node *n) {
    return n->kind == N_MEMBER && n->field->bitfield ? n->field : NULL;
}

void i_read(I386 *g, Node *n) {
    if (n->ty->is_atomic)
        error_tok(n->tok, "atomic access is unsupported on i386");
    if (n->kind == N_VAR && n->var->reg) {
        int reg = n->var->reg;
        if (reg != 4 && reg != 5)
            error_tok(n->tok, "unsupported register variable on i386");
        i_emit(g, "\tmovl %s, %%eax\n", reg == 4 ? "%esp" : "%ebp");
        return;
    }
    if (n->kind == N_COMPOUND) {
        i_discard(g, n->lhs);
        i_read(g, n->rhs);
        return;
    }
    Field *f = bits(n);
    if (f) {
        const char *mem = i_memory(n->lhs, (int)f->offset);
        if (!mem) {
            i_addr(g, n);
            i_emit(g, "\tmovl %%eax, %%ecx\n");
            mem = "(%ecx)";
        }
        bits_read(g, f, mem);
    } else {
        const char *mem = i_memory(n, 0);
        i_load(g, n->ty, mem ? mem : dynamic(g, n));
    }
}

static void zero_object(I386 *g, Node *n) {
    const char *mem = i_memory(n->lhs, 0);
    if (!mem) {
        i_addr(g, n->lhs);
        mem = "(%eax)";
    }
    int count = (int)n->bytes;
    if (count > 8) {
        memory_block(g, mem, count, true, false);
        return;
    }
    bool reg = count >= 4 && !strstr(mem, "%eax");
    if (reg)
        i_emit(g, "\txorl %%eax, %%eax\n");
    for (int off = 0; off < count;) {
        int bytes = count-off >= 4 ? 4 : count-off >= 2 ? 2 : 1;
        i_emit(g, "\tmov%s %s, %s\n", suffix(bytes), reg ? acc(bytes) : "$0", offset(mem, off));
        off += bytes;
    }
}

static int imm(int64_t k, int bytes) {
    return bytes == 1 ? (int8_t)k : bytes == 2 ? (int16_t)k : (int32_t)k;
}

/* If only AL or AX is consumed, no normalization or sign extension is
   needed. Preserve boolean conversion and the width of volatile loads. */
static void low_bits(I386 *g, Node *n, int size) {
    while (n->kind == N_CAST && n->ty->kind != TY_BOOL && integer(n->ty) &&
           integer(n->lhs->ty) && n->lhs->ty->size >= size)
        n = n->lhs;
    if ((size == 1 || size == 2) && integer(n->ty) && !n->ty->is_atomic &&
        (!n->ty->is_volatile || n->ty->size == size) && !bits(n) &&
        (n->kind == N_VAR || n->kind == N_MEMBER || n->kind == N_DEREF)) {
        const char *mem = i_memory(n, 0);
        if (!mem && n->kind != N_VAR)
            mem = dynamic(g, n);
        if (mem) {
            i_emit(g, "\tmov%s %s, %s\n", suffix(size), mem, acc(size));
            return;
        }
    }
    i_expr(g, n);
}

/* When the value is discarded, small integer assignments and updates
   can usually be performed by a single memory-destination instruction.
   Promotion and conversion back preserve the low bits of these operators. */
static bool in_place(I386 *g, Node *n, const char *mem, bool discard) {
    Type *ty = n->lhs->ty;
    if (ty->size > 4 || !(integer(ty) || ty->kind == TY_PTR))
        return false;
    Node *rhs = n->rhs;
    int size = (int)ty->size;
    if (n->kind == N_ASSIGN) {
        if (!discard || rhs->kind != N_INT)
            return false;
        if (!mem)
            mem = dynamic(g, n->lhs);
        if (size == 4 && !rhs->val && !strstr(mem, "%eax"))
            i_emit(g, "\txorl %%eax, %%eax\n\tmovl %%eax, %s\n", mem);
        else
            i_emit(g, "\tmov%s $%d, %s\n", suffix(size), imm(rhs->val, size), mem);
        return true;
    }
    if (n->kind != N_UPDATE || ty->kind == TY_BOOL ||
        (!discard && (ty->is_volatile || !mem || rhs->kind != N_INT)) ||
        !(integer(n->calc) || n->calc->kind == TY_PTR))
        return false;
    const char *op = n->op == N_ADD ? "add" : n->op == N_SUB ? "sub" :
                     n->op == N_BITAND ? "and" : n->op == N_BITOR ? "or" :
                     n->op == N_BITXOR ? "xor" : NULL;
    if (!op)
        return false;
    if (rhs->kind != N_INT) {
        if (!mem)
            return false;
        low_bits(g, rhs, size);
        i_emit(g, "\t%s%s %s, %s\n", op, suffix(size), acc(size), mem);
        return true;
    }
    if (!mem)
        mem = dynamic(g, n->lhs);
    if (!discard && n->post)
        i_load(g, ty, mem);
    int k = imm(rhs->val, size);
    if ((n->op == N_ADD || n->op == N_SUB) && (k == 1 || k == -1)) {
        bool inc = (k == 1) == (n->op == N_ADD);
        i_emit(g, "\t%s%s %s\n", inc ? "inc" : "dec", suffix(size), mem);
    } else {
        i_emit(g, "\t%s%s $%d, %s\n", op, suffix(size), k, mem);
    }
    if (!discard && !n->post)
        i_load(g, ty, mem);
    return true;
}

/* A single store through a pointer already in memory needs no address
   temporary. Delay that pointer read until the value is in EDX:EAX. */
const char *i_pointer_slot(Node *n, int *disp) {
    uint32_t off = 0;
    while (n->kind == N_MEMBER) {
        off += (uint32_t)n->field->offset;
        n = n->lhs;
    }
    if (n->kind != N_DEREF)
        return NULL;
    Node *p = n->lhs;
    if (p->kind == N_ADD && p->rhs->kind == N_INT) {
        off += (uint32_t)p->rhs->val;
        p = p->lhs;
    }
    *disp = (int32_t)off;
    return i_memory(p, 0);
}

static void assign(I386 *g, Node *n, bool discard) {
    Node *lhs = n->lhs;
    Type *ty = lhs->ty;
    if (ty->is_atomic)
        error_tok(n->tok, "atomic access is unsupported on i386");
    if (lhs->kind == N_VAR && lhs->var->reg)
        error_tok(lhs->tok, "cannot assign to a global register on i386");
    if (n->kind == N_ZERO) {
        zero_object(g, n);
        return;
    }
    Field *f = bits(lhs);
    const char *mem = f ? i_memory(lhs->lhs, (int)f->offset) : i_memory(lhs, 0);
    if (!f && in_place(g, n, mem, discard))
        return;

    /* Keep a dynamic destination stable over both the load and the store
       of a compound assignment, even if its base changes during the RHS. */
    const char *pointer = NULL, *old = NULL;
    int disp = 0;
    if (!mem && n->kind != N_UPDATE)
        pointer = i_pointer_slot(lhs, &disp);
    if (!mem && !pointer) {
        i_addr(g, lhs);
        pointer = i_frame(i_slot(g, 4, 4));
        i_emit(g, "\tmovl %%eax, %s\n", pointer);
        disp = 0;
    }
    if (n->kind == N_UPDATE) {
        if (f) {
            if (!mem)
                i_emit(g, "\tmovl %%eax, %%ecx\n");
            bits_read(g, f, mem ? mem : "(%ecx)");
        } else {
            i_load(g, ty, mem ? mem : "(%eax)");
        }
        if (n->post && !discard) {
            old = i_frame(i_slot(g, ty->size == 8 ? 8 : 4, 4));
            i_store(g, ty, old);
        }
        i_cast(g, ty, n->calc);
        i_binary(g, n->op, n->calc, n->rhs);
        i_cast(g, n->calc, ty);
    } else if (discard && n->kind == N_ASSIGN && integer(ty)) {
        low_bits(g, n->rhs, (int)ty->size);
    } else {
        i_expr(g, n->rhs);
    }
    if (!mem) {
        if (f)
            g->saves |= I_DI;
        i_emit(g, "\tmovl %s, %s\n", pointer, f ? "%edi" : "%ecx");
        mem = offset(f ? "(%edi)" : "(%ecx)", disp);
    }
    if (f)
        bits_write(g, f, mem, !discard && !old);
    else if (n->kind == N_COPY)
        memory_block(g, mem, (int)n->bytes, false, false);
    else if (aggregate(ty))
        memory_block(g, mem, (int)ty->size, false, !discard);
    else
        i_store(g, ty, mem);
    if (old)
        i_load(g, ty, old);
}

void i_assign(I386 *g, Node *n, bool discard) {
    int mark = g->used;
    assign(g, n, discard);
    g->used = mark;
}
