#include "x64.h"

/* Naturally aligned scalar atomics. Use the x86 sequentially consistent
   mapping for every memory order: MOV for loads, XCHG for stores, locked
   read-modify-write instructions and MFENCE for fences. */
enum { XCHG = 0x86, CMPXCHG = 0x0fb0, XADD = 0x0fc0 };

/* Each opcode above names the byte form. The next opcode selects a
   word, dword or qword according to the operand-size prefixes. */
static void atomic_mem(CG *g, int opcode, int size, int src) {
    if (opcode != XCHG) /* XCHG with memory is implicitly locked. */
        emit(g, 0xf0);
    if (size == 2)
        emit(g, 0x66);
    rm(g, opcode + (size != 1), size == 8, src, RDI, 0);
}

static int save_address(CG *g) {
    int off = slot(g, 8, 8);
    store(g, RBP, -off, RAX, 8);
    return off;
}

/* Keep the address in a register for common cases such as ++x and
   atomic_store(&flag, 0). A nonconstant operand can contain a call. */
static void value_arg(CG *g, Node *arg) {
    if (arg->kind == N_INT) {
        mov(g, RDI, RAX);
        imm(g, RAX, arg->val);
    } else {
        int address = save_address(g);
        gen_expr(g, arg);
        load(g, RDI, RBP, -address, 8, true);
    }
}

/* RDI = object address, RAX = operand. The front end already scaled
   pointer increments to bytes. Truncating the addend at the memory
   width also handles wraparound of signed atomic fetch operations. */
static void modify(CG *g, Type *ty, Type *calc, NodeKind op, bool post) {
    int size = (int)ty->size;
    if ((op == N_ADD || op == N_SUB) && ty->kind != TY_BOOL) {
        if (op == N_SUB)
            rr(g, 0xf7, size == 8, 3, RAX); /* NEG */
        if (!post)
            mov(g, RCX, RAX);
        atomic_mem(g, XADD, size, RAX);
        if (!post)
            alu(g, X_ADD, RAX, RCX, size == 8);
    } else {
        /* Evaluate both operands only once. On contention, redo the
           calculation with the latest value, never the source expressions.
           RSI keeps the right operand, R8 the expected object value. */
        Jump retry = {0};
        mov(g, RSI, RAX);
        if (ty->kind != TY_BOOL && (op == N_BITAND || op == N_BITOR || op == N_BITXOR)) {
            /* A failed CMPXCHG supplies the next input. Only its low
               object-width bits are needed for the logical operation. */
            load(g, RAX, RDI, 0, size, true);
            bind_jump(g, &retry);
            mov(g, RDX, RAX);
            int logic = op == N_BITAND ? X_AND : op == N_BITOR ? X_OR : X_XOR;
            alu(g, logic, RDX, RSI, size == 8);
        } else {
            bind_jump(g, &retry);
            load(g, RAX, RDI, 0, size, ty->is_unsigned);
            mov(g, R8, RAX);
            mov(g, RCX, RSI);
            int_binary(g, op, calc);
            if (ty->kind == TY_BOOL) {
                test_reg(g, RAX, true);
                setcc(g, CC_NE, RAX);
            }
            mov(g, RDX, RAX);
            mov(g, RAX, R8);
        }
        atomic_mem(g, CMPXCHG, size, RDX);
        jcc(g, CC_NE, &retry);
        if (!post)
            mov(g, RAX, RDX);
    }
    normalize(g, ty);
}

/* E.g. _Atomic int i; i *= 1.5. Preserve the evaluated right operand in
   its calculation type across retries, including x87 long double values. */
static void float_update(CG *g, Node *n, int address) {
    Type *ty = n->ty;
    Type *calc = n->calc;
    int right = slot(g, (int)calc->size, (int)calc->size);
    int left = slot(g, (int)calc->size, (int)calc->size);
    int old = slot(g, 8, 8);
    gen_store(g, calc, RBP, -right);

    Jump retry = {0};
    bind_jump(g, &retry);
    load(g, RDI, RBP, -address, 8, true);
    load(g, RAX, RDI, 0, (int)ty->size, ty->is_unsigned);
    store(g, RBP, -old, RAX, 8);
    gen_cast(g, ty, calc);
    gen_store(g, calc, RBP, -left);
    lea(g, RAX, RBP, -right);
    gen_load(g, calc);
    fp_binary(g, n->op, calc, left);
    gen_cast(g, calc, ty);
    mov(g, RDX, RAX);
    load(g, RAX, RBP, -old, 8, true);
    load(g, RDI, RBP, -address, 8, true);
    atomic_mem(g, CMPXCHG, (int)ty->size, RDX);
    jcc(g, CC_NE, &retry);
    if (!n->post)
        mov(g, RAX, RDX);
    normalize(g, ty);
}

void atomic_update(CG *g, Node *n) {
    int mark = g->used;
    gen_addr(g, n->lhs);
    if (floating(n->calc)) {
        int address = save_address(g);
        gen_expr(g, n->rhs);
        float_update(g, n, address);
    } else {
        value_arg(g, n->rhs);
        modify(g, n->ty, n->calc, n->op, n->post);
    }
    g->used = mark;
}

void gen_atomic(CG *g, Node *n) {
    if (n->builtin == BI_FENCE) {
        rr(g, 0x0fae, false, 6, 0); /* MFENCE */
        return;
    }

    int mark = g->used;
    Node *arg = n->lhs;
    Type *ty = arg->ty->base;
    int size = (int)ty->size;
    gen_expr(g, arg);
    if (n->builtin == BI_ATOMIC_LOAD) {
        load(g, RAX, RAX, 0, size, ty->is_unsigned);
        g->used = mark;
        return;
    }
    arg = arg->next;
    int expected = 0;
    if (n->builtin == BI_ATOMIC_CAS) {
        int address = save_address(g);
        gen_expr(g, arg);
        expected = save_address(g);
        gen_expr(g, arg->next);
        load(g, RDI, RBP, -address, 8, true);
    } else {
        value_arg(g, arg);
    }

    switch (n->builtin) {
    case BI_ATOMIC_STORE:
    case BI_ATOMIC_XCHG:
        atomic_mem(g, XCHG, size, RAX);
        if (n->builtin == BI_ATOMIC_XCHG)
            normalize(g, ty);
        break;
    case BI_ATOMIC_CAS: {
        /* CMPXCHG returns the current value in the accumulator on
           failure. The conditional store leaves its ZF intact for SETE. */
        Jump matched = {0};
        mov(g, RDX, RAX);
        load(g, RSI, RBP, -expected, 8, true);
        load(g, RAX, RSI, 0, size, true);
        atomic_mem(g, CMPXCHG, size, RDX);
        jcc(g, CC_E, &matched);
        store(g, RSI, 0, RAX, size);
        bind_jump(g, &matched);
        setcc(g, CC_E, RAX);
        break;
    }
    case BI_ATOMIC_ADD:
    case BI_ATOMIC_SUB:
    case BI_ATOMIC_AND:
    case BI_ATOMIC_OR:
    case BI_ATOMIC_XOR: {
        static const NodeKind ops[] = {N_ADD, N_SUB, N_BITAND, N_BITOR, N_BITXOR};
        modify(g, ty, size < 4 ? ty_int : ty, ops[n->builtin - BI_ATOMIC_ADD], true);
        break;
    }
    default:
        error_tok(n->tok, "unknown atomic operation");
    }
    g->used = mark;
}
