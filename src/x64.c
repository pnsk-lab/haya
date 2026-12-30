#include "x64.h"

/* The target and the self-hosting compiler are little endian. memcpy allows
   immediates to start at any byte, including in the middle of a jump chain. */
static unsigned char *room(CG *g, size_t n) {
    Buf *b = g->code;
    if (b->cap - b->len < n)
        reserve(b, n);
    return b->data + b->len;
}

void emit(CG *g, unsigned b) {
    *room(g, 1) = (unsigned char)b;
    g->code->len++;
}

void emit32(CG *g, uint32_t n) {
    memcpy(room(g, 4), &n, 4);
    g->code->len += 4;
}

void emit64(CG *g, uint64_t n) {
    memcpy(room(g, 8), &n, 8);
    g->code->len += 8;
}

static bool small(int64_t n) {
    return n >= -128 && n <= 127;
}

/* Without REX, byte register numbers 4..7 address AH..BH. Only the r/m
   operand of MOVZX/MOVSX uses byte registers. For group opcodes the reg
   field is an opcode extension, never a register. */
static bool byte_rex(int op, int reg, int base, bool mem) {
    bool b = !mem && base >= 4;
    if (reg < 4 && !b)
        return false;
    if ((op < 0x40 && (op & 5) == 0) || op == 0x84 || op == 0x86 ||
        op == 0x88 || op == 0x8a || op == 0x0fb0 || op == 0x0fc0)
        return true;
    return b && ((op & 0xfff0) == 0x0f90 || op == 0x0fb6 || op == 0x0fbe ||
                 op == 0x80 || op == 0xc0 || op == 0xc6 || op == 0xd0 ||
                 op == 0xd2 || op == 0xf6 || op == 0xfe);
}

/* Write optional REX and one or two opcode bytes. Legacy prefixes are
   emitted separately so they precede REX. */
static unsigned char *prefix(unsigned char *p, int op, bool w, int reg, int base, bool mem) {
    int rex = 0x40 | (w ? 8 : 0) | ((reg & 8) >> 1) | ((base & 8) >> 3);
    if (rex != 0x40 || byte_rex(op, reg, base, mem))
        *p++ = (unsigned char)rex;
    if (op > 255)
        *p++ = (unsigned char)(op >> 8);
    *p++ = (unsigned char)op;
    return p;
}

void rr(CG *g, int opcode, bool w, int reg, int rm_reg) {
    unsigned char *start = room(g, 4);
    unsigned char *p = prefix(start, opcode, w, reg, rm_reg, false);
    *p++ = (unsigned char)(0xc0 | ((reg & 7) << 3) | (rm_reg & 7));
    g->code->len += (size_t)(p - start);
}

/* Reserve once for the longest form: REX, two opcode bytes, ModR/M, SIB
   and disp32. The only SIB needed for base+offset is the no-index form. */
void rm(CG *g, int opcode, bool w, int reg, int base, int disp) {
    unsigned char *start = room(g, 9);
    unsigned char *p = prefix(start, opcode, w, reg, base, true);
    int r = (reg & 7) << 3;
    int b = base & 7;
    if (base == RIP) {
        *p++ = (unsigned char)(r | 5);
        memcpy(p, &disp, 4);
        p += 4;
    } else {
        /* mod=00, r/m=5 means RIP, so [rbp]/[r13] need a zero disp8. */
        int mod = !disp && b != RBP ? 0 : small(disp) ? 1 : 2;
        *p++ = (unsigned char)((mod << 6) | r | b);
        if (b == RSP)
            *p++ = 0x24;
        if (mod == 1) {
            *p++ = (unsigned char)disp;
        } else if (mod == 2) {
            memcpy(p, &disp, 4);
            p += 4;
        }
    }
    g->code->len += (size_t)(p - start);
}

void mov(CG *g, int dst, int src) {
    if (dst != src)
        rr(g, 0x89, true, src, dst);
}

/* Keep EFLAGS intact even for zero. A 32-bit destination clears the upper
   half; the C7 encoding instead sign-extends a negative 32-bit immediate. */
void imm(CG *g, int dst, int64_t val) {
    if ((uint64_t)val <= UINT32_MAX) {
        if (dst >= 8)
            emit(g, 0x41);
        emit(g, 0xb8 + (dst & 7));
        emit32(g, (uint32_t)val);
    } else if (val >= INT32_MIN && val < 0) {
        rr(g, 0xc7, true, 0, dst);
        emit32(g, (uint32_t)val);
    } else {
        emit(g, 0x48u | ((unsigned)dst >> 3));
        emit(g, 0xb8 + (dst & 7));
        emit64(g, (uint64_t)val);
    }
}

void lea(CG *g, int dst, int base, int disp) {
    rm(g, 0x8d, true, dst, base, disp);
}

void load(CG *g, int dst, int base, int disp, int size, bool uns) {
    switch (size) {
    case 1: rm(g, uns ? 0x0fb6 : 0x0fbe, !uns, dst, base, disp); break;
    case 2: rm(g, uns ? 0x0fb7 : 0x0fbf, !uns, dst, base, disp); break;
    case 4: rm(g, uns ? 0x8b : 0x63, !uns, dst, base, disp); break;
    case 8: rm(g, 0x8b, true, dst, base, disp); break;
    default: fatal("invalid integer load width %d", size);
    }
}

/* A scaled-index operand always carries a SIB byte. As with rm(),
   base RBP/R13 requires a displacement even at zero. The index may
   be any general-purpose register other than RSP. */
void sib(CG *g, int opcode, bool w, int reg, int base, int index, int scale, int disp) {
    unsigned char *start = room(g, 9);
    unsigned char *p = start;
    int mod = !disp && (base & 7) != RBP ? 0 : small(disp) ? 1 : 2;
    int rex = 0x40 | (w ? 8 : 0) | ((reg & 8) >> 1) | ((index & 8) >> 2) | ((base & 8) >> 3);
    if (rex != 0x40 || byte_rex(opcode, reg, base, true))
        *p++ = (unsigned char)rex;
    if (opcode > 255)
        *p++ = (unsigned char)(opcode >> 8);
    *p++ = (unsigned char)opcode;
    *p++ = (unsigned char)((mod << 6) | ((reg & 7) << 3) | 4);
    *p++ = (unsigned char)((scale << 6) | ((index & 7) << 3) | (base & 7));
    if (mod == 1)
        *p++ = (unsigned char)disp;
    else if (mod == 2) {
        memcpy(p, &disp, 4);
        p += 4;
    }
    g->code->len += (size_t)(p - start);
}

void indexed(CG *g, int base, int index, int scale, int disp, int size, bool uns) {
    int opcode = !size ? 0x8d : size == 4 && !uns ? 0x63 : 0x8b;
    if (size == 1 || size == 2)
        opcode = (uns ? 0x0fb6 : 0x0fbe) + size - 1;
    sib(g, opcode, !size || size == 8 || !uns, RAX, base, index, scale, disp);
}

void store(CG *g, int base, int disp, int src, int size) {
    if (size == 2)
        emit(g, 0x66);
    else if (size != 1 && size != 4 && size != 8)
        fatal("invalid integer store width %d", size);
    rm(g, size == 1 ? 0x88 : 0x89, size == 8, src, base, disp);
}

void alu(CG *g, int op, int dst, int src, bool w) {
    rr(g, (op << 3) | 1, w, src, dst);
}

void alui(CG *g, int op, int dst, int32_t n, bool w) {
    if (small(n)) {
        rr(g, 0x83, w, op, dst);
        emit(g, (unsigned char)n);
    } else {
        if (dst == RAX) {
            if (w)
                emit(g, 0x48);
            emit(g, ((unsigned)op << 3) | 5);
        } else {
            rr(g, 0x81, w, op, dst);
        }
        emit32(g, (uint32_t)n);
    }
}

void shift(CG *g, int op, int dst, int count, bool w) {
    if (count == -1 || count == 1)
        rr(g, count == 1 ? 0xd1 : 0xd3, w, op, dst);
    else {
        rr(g, 0xc1, w, op, dst);
        emit(g, (unsigned char)count);
    }
}

void test_reg(CG *g, int reg, bool w) {
    rr(g, 0x85, w, reg, reg);
}

void setcc(CG *g, int cc, int dst) {
    rr(g, 0x0f90 | cc, false, 0, dst);
    rr(g, 0x0fb6, false, dst, dst);
}

/* Before binding, each rel32 operand holds the offset+1 of the previous
   operand, terminating with zero. Offsets survive code buffer growth. */
static void branch(CG *g, int cc, Jump *j) {
    size_t pos = g->code->len;
    if (pos > INT32_MAX - 6)
        fatal("code section exceeds 2 GiB");
    if (j->offset && cc != LOCAL_CALL) {
        int64_t d = (int64_t)j->offset - 1 - (int64_t)pos - 2;
        if (small(d)) {
            emit(g, cc < 0 ? 0xeb : 0x70 | (unsigned)cc);
            emit(g, (unsigned char)d);
            if (track_flow())
                flow_edge(g, pos, cc);
            return;
        }
    }
    if (cc < 0) {
        emit(g, cc == LOCAL_CALL ? 0xe8 : 0xe9);
    } else {
        emit(g, 0x0f);
        emit(g, 0x80 | (unsigned)cc);
    }
    size_t off = g->code->len;
    if (j->offset) {
        emit32(g, (uint32_t)(j->offset - 1 - off - 4));
    } else {
        emit32(g, (uint32_t)j->last);
        j->last = off + 1;
    }
    if (track_flow())
        flow_edge(g, pos, cc);
}

void jcc(CG *g, int cc, Jump *target) { branch(g, cc, target); }
void jmp(CG *g, Jump *target) {
    branch(g, LOCAL_JUMP, target);
    g->stopped = g->code->len + 1;
}

void bind_jump(CG *g, Jump *target) {
    g->stopped = 0;
    if (target->offset)
        fatal("duplicate code label");
    size_t pos = g->code->len;
    if (pos > INT32_MAX)
        fatal("code section exceeds 2 GiB");
    target->offset = pos + 1;
    while (target->last) {
        size_t off = target->last - 1;
        unsigned char *p = g->code->data + off;
        uint32_t prev;
        memcpy(&prev, p, 4);
        uint32_t delta = (uint32_t)(pos - off - 4);
        memcpy(p, &delta, 4);
        target->last = prev;
    }
}

void address_symbol(CG *g, int dst, Symbol *sym) {
    if (sym->kind == SYM_TLS) {
        /* Keep other argument registers intact when passing a TLS
           address directly. Both models start from the thread pointer. */
        emit(g, 0x64);
        emit(g, 0x48 | ((dst & 8) >> 1));
        emit(g, 0x8b);
        emit(g, 0x04 | ((dst & 7) << 3));
        emit(g, 0x25);
        emit32(g, 0);
        int model = sym->tls_model ? sym->tls_model : opt.tls_model;
        if (model == TLS_INITIAL_EXEC) {
            /* Initial-exec. A library loaded at startup gets its signed
               offset through a GOT slot populated by the loader. */
            rm(g, 0x03, true, dst, RIP, 0);
            relocate(g->obj, SEC_TEXT, g->code->len - 4, REL_GOTTPOFF, sym, -4);
            return;
        }
        /* Local-exec offsets are fixed by the executable's linker. */
        emit(g, (dst & 8) ? 0x4d : 0x48);
        emit(g, 0x8d);
        emit(g, 0x80 | ((dst & 7) << 3) | (dst & 7));
        if ((dst & 7) == RSP) emit(g, 0x24);
        relocate(g->obj, SEC_TEXT, g->code->len, REL_TPOFF32, sym, 0);
        emit32(g, 0);
        return;
    }
    /* A kernel may execute from its physical mapping while computing
       a symbol's link-time virtual address.  Those two addresses differ
       during early boot. Direct scalar accesses instead use RIP-relative
       operands in codegen.c. */
    if (opt.kernel) {
        rr(g, 0xc7, true, 0, dst);
        relocate(g->obj, SEC_TEXT, g->code->len, REL_32S, sym, 0);
        emit32(g, 0);
        return;
    }
    bool direct = direct_symbol(sym);
    rm(g, direct ? 0x8d : 0x8b, true, dst, RIP, 0);
    relocate(g->obj, SEC_TEXT, g->code->len - 4,
             direct ? REL_PC32 : REL_REX_GOTPCRELX, sym, -4);
}

static void branch_symbol(CG *g, Symbol *sym, bool call) {
    emit(g, call ? 0xe8 : 0xe9);
    relocate(g->obj, SEC_TEXT, g->code->len, REL_PLT32, sym, -4);
    emit32(g, 0);
}

void call_symbol(CG *g, Symbol *sym) {
    branch_symbol(g, sym, true);
}

/* In a call, the outer CALL stacks the ordinary return address. The
   inner CALL stacks the speculation trap's address, replaced by the
   actual transfer target before RET. A computed goto omits the outer
   CALL, leaving RSP unchanged on entry to the destination label. */
static void inline_thunk(CG *g, bool call) {
    Jump body = {0}, trap = {0}, target = {0}, site = {0};
    if (call)
        jmp(g, &site);
    bind_jump(g, &body);
    branch(g, LOCAL_CALL, &target);
    bind_jump(g, &trap);
    emit(g, 0xf3); emit(g, 0x90);                /* pause */
    emit(g, 0x0f); emit(g, 0xae); emit(g, 0xe8); /* lfence */
    jmp(g, &trap);
    bind_jump(g, &target);
    store(g, RSP, 0, call ? R11 : RAX, 8);
    emit(g, 0xc3);
    if (call) {
        bind_jump(g, &site);
        branch(g, LOCAL_CALL, &body);
    }
}

void indirect_branch(CG *g, bool call) {
    int mode = indirect_mode(g->fn->var);
    if (mode == THUNK_DEFAULT || mode == THUNK_KEEP) {
        rr(g, 0xff, false, call ? 2 : 4, call ? R11 : RAX);
        return;
    }
    /* Even a computed goto in an otherwise leaf function temporarily
       pushes a word. Reserve local storage outside the red zone. */
    g->dynamic_stack = true;
    if (mode == THUNK_INLINE) {
        inline_thunk(g, call);
    } else {
        /* The extra byte leaves room for a kernel's six-byte replacement
           sequence when the target register needs a REX prefix. */
        if (call && opt.indirect_cs)
            emit(g, 0x2e);
        const char *name = call ? "__x86_indirect_thunk_r11" : "__x86_indirect_thunk_rax";
        branch_symbol(g, symbol(g->obj, name, false), call);
    }
}

void function_return(CG *g) {
    Var *fn = g->fn->var;
    int mode = fn->function_return ? fn->function_return : opt.function_return;
    if (g->tail.target && !g->tail.loop) {
        branch_symbol(g, g->tail.target, false);
        fn->sym->return_size = 5;
    } else if (mode == THUNK_EXTERN) {
        branch_symbol(g, symbol(g->obj, "__x86_return_thunk", false), false);
        fn->sym->return_size = 5;
    } else {
        emit(g, 0xc3);
        fn->sym->return_size = 1;
    }
}

static void xmm_mem(CG *g, int op, int xmm, int base, int disp, int size) {
    if (size == 4)
        emit(g, 0xf3);
    else if (size == 8)
        emit(g, 0xf2);
    else if (size != 16)
        fatal("invalid SIMD load/store width %d", size);
    rm(g, op, false, xmm, base, disp);
}

void xmm_load(CG *g, int xmm, int base, int disp, int size) {
    xmm_mem(g, 0x0f10, xmm, base, disp, size);
}

void xmm_store(CG *g, int base, int disp, int xmm, int size) {
    xmm_mem(g, 0x0f11, xmm, base, disp, size);
}
