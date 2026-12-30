#include "x64.h"

/* Linux enters _start with argc at [rsp] and, for a dynamically linked
   process, the loader's finalization hook in rdx. No CRT object is needed. */
static Symbol *function(Object *obj, const char *name) {
    Symbol *s = symbol(obj, name, false);
    s->kind = SYM_FUNC;
    return s;
}

static CG emitter(Object *obj, Symbol *s) {
    CG g = {0};
    g.obj = obj;
    g.code = &obj->sec[SEC_TEXT].buf;
    s->sec = SEC_TEXT;
    s->value = g.code->len;
    return g;
}

static void weak_entry(CG *g, const char *name, size_t begin) {
    Symbol *s = function(g->obj, name);
    s->sec = SEC_TEXT;
    s->weak = true;
    s->value = begin;
    s->size = g->code->len - begin;
}

/* setjmp.h reserves eight words for callee-saved registers, the caller's
   post-return stack pointer and the return PC. Linux rt_sigprocmask
   uses only the first eight bytes of sigset_t. A syscall leaves r8/r9
   intact, so neither routine needs to create a frame of its own. */
static void jump_support(CG *g) {
    static const int saved[] = { RBX, RBP, R12, R13, R14, R15 };
    enum { STACK = 48, PC = 56, HAS_MASK = 64, MASK = 72, RT_SIGPROCMASK = 14 };
    Jump save = {0}, done = {0}, restore = {0};
    size_t pos = g->code->len;
    imm(g, RSI, 1);
    jmp(g, &save);
    weak_entry(g, "setjmp", pos);
    pos = g->code->len;
    alu(g, X_XOR, RSI, RSI, false);
    weak_entry(g, "_setjmp", pos);
    pos = g->code->len;
    bind_jump(g, &save);
    for (size_t i = 0; i < COUNT(saved); i++)
        store(g, RDI, (int)i * 8, saved[i], 8);
    lea(g, RAX, RSP, 8);
    store(g, RDI, STACK, RAX, 8);
    load(g, RAX, RSP, 0, 8, true);
    store(g, RDI, PC, RAX, 8);
    store(g, RDI, HAS_MASK, RSI, 4);
    test_reg(g, RSI, false);
    jcc(g, CC_E, &done);
    mov(g, R8, RDI);
    lea(g, RDX, RDI, MASK);
    alu(g, X_XOR, RSI, RSI, false);
    alu(g, X_XOR, RDI, RDI, false);
    imm(g, R10, 8);
    imm(g, RAX, RT_SIGPROCMASK);
    emit(g, 0x0f); emit(g, 0x05);
    test_reg(g, RAX, true);
    setcc(g, CC_E, RAX);
    store(g, R8, HAS_MASK, RAX, 4);
    bind_jump(g, &done);
    alu(g, X_XOR, RAX, RAX, false);
    emit(g, 0xc3);
    weak_entry(g, "__sigsetjmp", pos);
    weak_entry(g, "sigsetjmp", pos);

    pos = g->code->len;
    mov(g, R8, RDI);
    mov(g, R9, RSI);
    load(g, RAX, RDI, HAS_MASK, 4, true);
    test_reg(g, RAX, false);
    jcc(g, CC_E, &restore);
    lea(g, RSI, RDI, MASK);
    alu(g, X_XOR, RDX, RDX, false);
    imm(g, RDI, 2); /* SIG_SETMASK */
    imm(g, R10, 8);
    imm(g, RAX, RT_SIGPROCMASK);
    emit(g, 0x0f); emit(g, 0x05);
    bind_jump(g, &restore);
    mov(g, RAX, R9);
    /* Carry is set exactly when the 32-bit argument is zero. */
    alui(g, X_CMP, RAX, 1, false);
    alui(g, X_ADC, RAX, 0, false);
    for (size_t i = 0; i < COUNT(saved); i++)
        load(g, saved[i], R8, (int)i * 8, 8, true);
    load(g, RSP, R8, STACK, 8, true);
    rm(g, 0xff, false, 4, R8, PC); /* jmp *PC(%r8) */
    weak_entry(g, "longjmp", pos);
    weak_entry(g, "_longjmp", pos);
    weak_entry(g, "siglongjmp", pos);
}

/* x87 and SSE have distinct status and control registers. Expose just
   the register transfers to the standalone C implementation in libm.
   FNSTENV masks traps as a side effect, so restore immediately. */
static void fenv_support(CG *g) {
    size_t pos = g->code->len;
    rm(g, 0xd9, false, 6, RDI, 0);      /* fnstenv */
    rm(g, 0xd9, false, 4, RDI, 0);      /* fldenv */
    rm(g, 0x0fae, false, 3, RDI, 28);   /* stmxcsr */
    emit(g, 0xc3);
    weak_entry(g, "__haya_fe_read", pos);

    pos = g->code->len;
    emit(g, 0xdb); emit(g, 0xe2);       /* fnclex before replacing state */
    rm(g, 0xd9, false, 4, RDI, 0);      /* fldenv */
    rm(g, 0x0fae, false, 2, RDI, 28);   /* ldmxcsr */
    test_reg(g, RSI, false);
    emit(g, 0x74); emit(g, 1);          /* jz over fwait */
    emit(g, 0x9b);                      /* deliver an explicitly raised trap */
    emit(g, 0xc3);
    weak_entry(g, "__haya_fe_write", pos);

    pos = g->code->len;
    rm(g, 0xd9, false, 7, RDI, 0);      /* fnstcw */
    rm(g, 0xdd, false, 7, RDI, 2);      /* fnstsw */
    rm(g, 0x0fae, false, 3, RDI, 4);    /* stmxcsr */
    emit(g, 0xc3);
    weak_entry(g, "__haya_fe_status", pos);
}

Object *startup(bool standalone) {
    Object *obj = new_object("<startup>");
    Symbol *start = function(obj, "_start");
    CG g = emitter(obj, start);
    alu(&g, X_XOR, RBP, RBP, false);
    if (standalone) {
        load(&g, RDI, RSP, 0, 8, true);
        lea(&g, RSI, RSP, 8);
        /* envp = argv + argc + 1 */
        emit(&g, 0x48); emit(&g, 0x8d); emit(&g, 0x54); emit(&g, 0xfe); emit(&g, 8);
        alui(&g, X_AND, RSP, -16, true);
        call_symbol(&g, function(obj, "__haya_start"));
    } else {
        mov(&g, R9, RDX);
        emit(&g, 0x5e); /* pop rsi */
        mov(&g, RDX, RSP);
        alui(&g, X_AND, RSP, -16, true);
        emit(&g, 0x50);
        emit(&g, 0x54); /* stack_end */
        alu(&g, X_XOR, R8, R8, false);
        alu(&g, X_XOR, RCX, RCX, false);
        address_symbol(&g, RDI, function(obj, "main"));
        call_symbol(&g, function(obj, "__libc_start_main"));
    }
    emit(&g, 0xf4);
    start->size = g.code->len - start->value;
    if (standalone) {
        /* SysV function arguments to Linux system call registers.
           The C runtime converts negative kernel errors to errno. */
        Symbol *s = function(obj, "syscall");
        g = emitter(obj, s);
        mov(&g, RAX, RDI);
        mov(&g, RDI, RSI);
        mov(&g, RSI, RDX);
        mov(&g, RDX, RCX);
        mov(&g, R10, R8);
        mov(&g, R8, R9);
        load(&g, R9, RSP, 8, 8, true);
        emit(&g, 0x0f); emit(&g, 0x05); emit(&g, 0xc3);
        s->size = g.code->len - s->value;
        jump_support(&g);
        fenv_support(&g);
        /* A signal handler returns directly here with its kernel frame
           on the stack. Even a normal C prologue would move that frame. */
        size_t pos = g.code->len;
        imm(&g, RAX, 15); /* rt_sigreturn */
        emit(&g, 0x0f); emit(&g, 0x05);
        weak_entry(&g, "__haya_restore_rt", pos);
    }
    return obj;
}

static void wrapper(Object *obj, const char *name, const char *target, Symbol *handle) {
    Symbol *s = map_get(&obj->globals, name);
    if (!s || s->sec || !s->referenced)
        return;
    s->kind = SYM_FUNC;
    CG g = emitter(obj, s);
    alu(&g, X_XOR, RSI, RSI, false);
    if (handle) {
        s->visibility = VIS_HIDDEN;
        address_symbol(&g, RDX, handle);
    } else {
        alu(&g, X_XOR, RDX, RDX, false);
    }
    emit(&g, 0xe9);
    relocate(obj, SEC_TEXT, g.code->len, REL_PLT32, function(obj, target), -4);
    emit32(&g, 0);
    s->size = g.code->len - s->value;
}

void add_wrappers(Object *obj, bool shared) {
    /* glibc normally supplies these thin adapters in libc_nonshared.a. */
    Symbol *handle = shared ? map_get(&obj->globals, "__dso_handle") : NULL;
    wrapper(obj, "atexit", "__cxa_atexit", handle);
    wrapper(obj, "at_quick_exit", "__cxa_at_quick_exit", handle);
    if (handle) {
        /* The DSO's callbacks must run while its code is still mapped.
           __cxa_finalize removes them from the process-wide exit list. */
        Symbol *f = symbol(obj, ".Lhaya.finalize", true);
        f->kind = SYM_FUNC;
        CG g = emitter(obj, f);
        address_symbol(&g, RDI, handle);
        emit(&g, 0xe9);
        relocate(obj, SEC_TEXT, g.code->len, REL_PLT32, function(obj, "__cxa_finalize"), -4);
        emit32(&g, 0);
        f->size = g.code->len - f->value;
        size_t off = section_alloc(obj, SEC_FINI, 8, 8);
        relocate(obj, SEC_FINI, off, REL_64, f, 0);
    }
}
