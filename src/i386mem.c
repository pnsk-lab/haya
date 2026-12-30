#include "i386.h"

static const char *suffix(int size);
static const char *acc(int size);
static const char *cxreg(int size);

/* A direct operand must remain valid across arbitrary code generation.
   In particular, a pointer in a local variable is not a direct operand.
   An array in that same frame slot has a stable address. */
static const char *memory(Node *n, int extra, bool atomic) {
    if (n->ty->is_atomic && !atomic)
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
    if (n->kind != N_VAR || n->var->is_vla || n->var->reg ||
        (n->ty->is_atomic && !atomic))
        return NULL;
    Var *v = n->var;
    if (!v->sym)
        return i_frame((int32_t)(off - v->offset));
    if (opt.i386_pic)
        return NULL; /* needs the GOT base, so this is a dynamic operand */
    const char *name = i_symbol(v->sym);
    return off ? format("%s%+d", name, (int32_t)off) : name;
}

const char *i_memory(Node *n, int extra) {
    return memory(n, extra, false);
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
    const char *mem = memory(n, 0, true);
    if (!mem)
        mem = dynamic(g, n);
    if (strcmp(mem, "(%eax)"))
        address(g, mem, "%eax");
}

/* i686 adds CMPXCHG and CMPXCHG8B to the baseline. Keep the object
   address in a frame slot while evaluating operands: wide arithmetic may
   use every callee-saved scratch register. */
static void pin_live(I386 *g) {
    if (g->used > g->live)
        g->live = g->used;
}

static void require_atomics(Token *t) {
    if (opt.x86_arch < 686)
        error_tok(t, "atomic access requires -march=i686");
}

static void atomic_address(I386 *g, Node *n) {
    const char *mem = memory(n, 0, true);
    if (!mem)
        mem = dynamic(g, n);
    g->saves |= I_DI;
    address(g, mem, "%edi");
}

static int save_atomic_address(I386 *g, Node *n) {
    atomic_address(g, n);
    int slot = i_slot(g, 4, 4);
    pin_live(g);
    i_emit(g, "\tmovl %%edi, %s\n", i_frame(slot));
    return slot;
}

static void load_atomic_address(I386 *g, int slot) {
    g->saves |= I_DI;
    i_emit(g, "\tmovl %s, %%edi\n", i_frame(slot));
}

/* Copy an operand into backend-owned frame storage before a retry loop.
   Represent it as an ordinary local so the expression emitter can reread
   the stable value without repeating calls, volatile accesses or atomics. */
static Node *atomic_temp(I386 *g, Node *rhs) {
    if (rhs->kind == N_INT)
        return rhs;
    Type *ty = unqualified(rhs->ty);
    int bytes = ty->size == 8 ? 8 : 4;
    int slot = i_slot(g, bytes, 4);
    pin_live(g);
    i_expr(g, rhs);
    i_store(g, ty, i_frame(slot));
    Var *v = NEW(Var);
    v->ty = ty;
    v->align = 4;
    v->offset = -slot;
    v->tok = rhs->tok;
    return ref_var(v, rhs->tok);
}

static void normalize_atomic(I386 *g, Type *ty) {
    if (ty->size == 1)
        i_emit(g, "\tmov%sl %%al, %%eax\n", ty->is_unsigned ? "zb" : "sb");
    else if (ty->size == 2)
        i_emit(g, "\tmov%sl %%ax, %%eax\n", ty->is_unsigned ? "zw" : "sw");
}

static void atomic_load_edi(I386 *g, Type *ty) {
    if (ty->size == 8) {
        g->saves |= I_BX;
        i_emit(g, "\txorl %%eax, %%eax\n\txorl %%edx, %%edx\n"
                  "\txorl %%ebx, %%ebx\n\txorl %%ecx, %%ecx\n"
                  "\tlock cmpxchg8b (%%edi)\n");
    } else {
        i_load(g, ty, "(%edi)");
    }
}

/* EDX:EAX contains the value being stored. XCHG is implicitly locked;
   the 64-bit store is a compare/exchange retry loop. When KEEP is false,
   the result is the overwritten object value instead. */
static void atomic_store_value(I386 *g, Type *ty, int addrslot, bool keep) {
    int size = (int)ty->size;
    if (size <= 4) {
        if (keep)
            i_emit(g, "\tmovl %%eax, %%ecx\n");
        load_atomic_address(g, addrslot);
        i_emit(g, "\txchg%s %s, (%%edi)\n", suffix(size), acc(size));
        if (keep)
            i_emit(g, "\tmovl %%ecx, %%eax\n");
        return;
    }
    g->saves |= I_BX;
    const char *retry = i_new_label(g);
    i_emit(g, "\tmovl %%eax, %%ebx\n\tmovl %%edx, %%ecx\n"
              "\txorl %%eax, %%eax\n\txorl %%edx, %%edx\n");
    load_atomic_address(g, addrslot);
    i_emit(g, "%s:\n\tlock cmpxchg8b (%%edi)\n\tjne %s\n", retry, retry);
    if (keep)
        i_emit(g, "\tmovl %%ebx, %%eax\n\tmovl %%ecx, %%edx\n");
}

/* Evaluate a compound operation with the immutable RHS in the frame. XADD
   handles small add/subtract updates directly. Other operations use CMPXCHG
   retries; the non-atomic load at the head of each retry is only a hint. */
static void atomic_rmw(I386 *g, Type *ty, Type *calc, NodeKind op, bool post,
                       int addrslot, Node *rhs, bool discard) {
    int size = (int)ty->size;
    if ((op == N_ADD || op == N_SUB) && ty->kind != TY_BOOL && size <= 4) {
        /* XADD performs the whole byte/word/dword update in one locked
           instruction. Only a compare/exchange loop can update a qword. */
        i_expr(g, rhs);
        if (op == N_SUB)
            i_emit(g, "\tnegl %%eax\n");
        if (!post && !discard)
            i_emit(g, "\tmovl %%eax, %%ecx\n");
        load_atomic_address(g, addrslot);
        i_emit(g, "\tlock xadd%s %s, (%%edi)\n", suffix(size), acc(size));
        if (discard)
            return;
        normalize_atomic(g, ty);
        if (!post) {
            i_emit(g, "\taddl %%ecx, %%eax\n");
            normalize_atomic(g, ty);
        }
        return;
    }
    int old = i_slot(g, size == 8 ? 8 : 4, 4);
    pin_live(g);
    const char *retry = i_new_label(g);
    i_emit(g, "%s:\n", retry);
    load_atomic_address(g, addrslot);
    atomic_load_edi(g, ty);
    i_emit(g, "\tmovl %%eax, %s\n", i_frame(old));
    if (size == 8)
        i_emit(g, "\tmovl %%edx, %s\n", i_frame(old + 4));
    i_cast(g, ty, calc);
    i_binary(g, op, calc, rhs);
    i_cast(g, calc, ty);
    if (size == 8) {
        g->saves |= I_BX;
        i_emit(g, "\tmovl %%eax, %%ebx\n\tmovl %%edx, %%ecx\n"
                  "\tmovl %s, %%eax\n\tmovl %s, %%edx\n",
               i_frame(old), i_frame(old + 4));
        load_atomic_address(g, addrslot);
        i_emit(g, "\tlock cmpxchg8b (%%edi)\n");
    } else {
        i_emit(g, "\tmovl %%eax, %%ecx\n\tmovl %s, %%eax\n", i_frame(old));
        load_atomic_address(g, addrslot);
        i_emit(g, "\tlock cmpxchg%s %s, (%%edi)\n", suffix(size), cxreg(size));
    }
    i_emit(g, "\tjne %s\n", retry);
    if (discard)
        return;
    if (!post) {
        if (size == 8)
            i_emit(g, "\tmovl %%ebx, %%eax\n\tmovl %%ecx, %%edx\n");
        else
            i_emit(g, "\tmovl %%ecx, %%eax\n");
    }
    normalize_atomic(g, ty);
}

static void atomic_assign(I386 *g, Node *n, bool discard) {
    int live = g->live;
    Type *ty = unqualified(n->lhs->ty);
    int addrslot = save_atomic_address(g, n->lhs);
    if (n->kind == N_UPDATE) {
        Node *rhs = atomic_temp(g, n->rhs);
        atomic_rmw(g, ty, n->calc, n->op, n->post, addrslot, rhs, discard);
        g->live = live;
        return;
    }
    if (n->kind == N_ZERO) {
        i_emit(g, "\txorl %%eax, %%eax\n");
        if (ty->size == 8)
            i_emit(g, "\txorl %%edx, %%edx\n");
    } else {
        if (n->kind != N_ASSIGN)
            error_tok(n->tok, "unsupported atomic assignment on i386");
        i_expr(g, n->rhs);
    }
    atomic_store_value(g, ty, addrslot, !discard);
    g->live = live;
}

static void atomic_cas(I386 *g, Node *n, Type *ty, int addrslot) {
    Node *expected = n->lhs->next;
    Node *wanted = atomic_temp(g, expected->next);
    int expslot = i_slot(g, 4, 4);
    pin_live(g);
    i_expr(g, expected);
    i_emit(g, "\tmovl %%eax, %s\n", i_frame(expslot));

    int size = (int)ty->size;
    g->saves |= I_SI;
    load_atomic_address(g, addrslot);
    i_emit(g, "\tmovl %s, %%esi\n", i_frame(expslot));
    i_expr(g, wanted);
    if (size == 8) {
        g->saves |= I_BX;
        i_emit(g, "\tmovl %%eax, %%ebx\n\tmovl %%edx, %%ecx\n"
                  "\tmovl (%%esi), %%eax\n\tmovl 4(%%esi), %%edx\n"
                  "\tlock cmpxchg8b (%%edi)\n");
    } else {
        i_emit(g, "\tmovl %%eax, %%ecx\n");
        if (size == 1)
            i_emit(g, "\tmovzbl (%%esi), %%eax\n");
        else if (size == 2)
            i_emit(g, "\tmovzwl (%%esi), %%eax\n");
        else
            i_emit(g, "\tmovl (%%esi), %%eax\n");
        i_emit(g, "\tlock cmpxchg%s %s, (%%edi)\n", suffix(size), cxreg(size));
    }
    const char *matched = i_new_label(g);
    i_emit(g, "\tje %s\n", matched);
    if (size == 1)
        i_emit(g, "\tmovb %%al, (%%esi)\n");
    else if (size == 2)
        i_emit(g, "\tmovw %%ax, (%%esi)\n");
    else {
        i_emit(g, "\tmovl %%eax, (%%esi)\n");
        if (size == 8)
            i_emit(g, "\tmovl %%edx, 4(%%esi)\n");
    }
    i_emit(g, "%s:\n\tsete %%al\n\tmovzbl %%al, %%eax\n", matched);
}

void i_atomic_builtin(I386 *g, Node *n) {
    require_atomics(n->tok);
    int live = g->live;
    if (n->builtin == BI_FENCE) {
        /* MFENCE postdates the Pentium Pro; a locked stack access is the
           i686 sequentially consistent fence. */
        i_emit(g, "\tlock orl $0, (%%esp)\n");
        g->live = live;
        return;
    }
    Node *ptr = n->lhs;
    Type *ty = unqualified(ptr->ty->base);
    if (!integer(ty) && ty->kind != TY_PTR)
        error_tok(ptr->tok, "atomic operation requires an integer or pointer object");
    if (ty->size != 1 && ty->size != 2 && ty->size != 4 && ty->size != 8)
        error_tok(ptr->tok, "unsupported atomic object size");
    int addrslot = i_slot(g, 4, 4);
    pin_live(g);
    Node *pointee = ptr;
    while (pointee->kind == N_CAST && pointee->ty->kind == TY_PTR)
        pointee = pointee->lhs;
    if (pointee->kind == N_ADDR) {
        atomic_address(g, pointee->lhs);
        i_emit(g, "\tmovl %%edi, %s\n", i_frame(addrslot));
    } else {
        i_expr(g, ptr);
        i_emit(g, "\tmovl %%eax, %s\n", i_frame(addrslot));
    }
    Node *value = ptr->next;
    switch (n->builtin) {
    case BI_ATOMIC_LOAD:
        load_atomic_address(g, addrslot);
        atomic_load_edi(g, ty);
        break;
    case BI_ATOMIC_STORE:
        i_expr(g, value);
        atomic_store_value(g, ty, addrslot, false);
        break;
    case BI_ATOMIC_XCHG:
        i_expr(g, value);
        atomic_store_value(g, ty, addrslot, false);
        normalize_atomic(g, ty);
        break;
    case BI_ATOMIC_CAS:
        atomic_cas(g, n, ty, addrslot);
        break;
    case BI_ATOMIC_ADD: case BI_ATOMIC_SUB: case BI_ATOMIC_AND:
    case BI_ATOMIC_OR: case BI_ATOMIC_XOR: {
        static const NodeKind ops[] = {N_ADD, N_SUB, N_BITAND, N_BITOR, N_BITXOR};
        Node *rhs = atomic_temp(g, value);
        Type *calc = ty->size < 4 ? ty_int : ty;
        atomic_rmw(g, ty, calc, ops[n->builtin - BI_ATOMIC_ADD], true,
                   addrslot, rhs, false);
        break;
    }
    default:
        error_tok(n->tok, "unknown atomic operation");
    }
    g->live = live;
}

static const char *suffix(int size) {
    return size == 1 ? "b" : size == 2 ? "w" : "l";
}

static const char *acc(int size) {
    return size == 1 ? "%al" : size == 2 ? "%ax" : "%eax";
}

static const char *cxreg(int size) {
    return size == 1 ? "%cl" : size == 2 ? "%cx" : "%ecx";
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
    if (n->ty->is_atomic) {
        require_atomics(n->tok);
        atomic_address(g, n);
        atomic_load_edi(g, unqualified(n->ty));
        return;
    }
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
    if (ty->is_atomic) {
        require_atomics(n->tok);
        atomic_assign(g, n, discard);
        return;
    }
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
