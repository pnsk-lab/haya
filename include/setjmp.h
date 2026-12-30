#ifndef __HAYA_SETJMP_H
#define __HAYA_SETJMP_H

#include <__haya_types.h>

/* Eight callee state slots, a save-mask flag, padding and a signal mask. */
struct __haya_jump_state {
    long __regs[8];
    int __mask_saved;
    sigset_t __mask;
};

typedef struct __haya_jump_state jmp_buf[1];
typedef struct __haya_jump_state sigjmp_buf[1];

int setjmp(jmp_buf);
int _setjmp(jmp_buf);
int __sigsetjmp(sigjmp_buf, int);
#define setjmp(env) _setjmp(env)
#define sigsetjmp(env, save) __sigsetjmp((env), (save))
_Noreturn void longjmp(jmp_buf, int);
_Noreturn void _longjmp(jmp_buf, int);
_Noreturn void siglongjmp(sigjmp_buf, int);

#endif
