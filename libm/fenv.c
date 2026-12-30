/* The x87 and SSE units both use bits 0..5 for sticky exceptions, but
   shift the masks by seven and the rounding direction by three in MXCSR. */
#include <fenv.h>
#include <stddef.h>

enum {
    HW_EXCEPT = 0x3f, ROUND = 0xc00, STACK_FAULT = 0x40,
    SUMMARY = 0x8080, /* x87 exception summary and busy bits */
    CW = 0, SW = 1
};

/* FNSTENV writes a 28-byte structure, beginning with three 16-bit
   quantities padded to 32 bits: control, status and tag word. */
typedef struct { unsigned short control, status; unsigned mxcsr; } Status;
_Static_assert(offsetof(fenv_t, __mxcsr) == 28 && offsetof(Status, mxcsr) == 4,
               "floating-point environment layout");
extern void __haya_fe_read(fenv_t *);
extern void __haya_fe_write(const fenv_t *, int raise);
extern void __haya_fe_status(Status *);

int fegetenv(fenv_t *env) {
    __haya_fe_read(env);
    return 0;
}

int fesetenv(const fenv_t *env) {
    static const fenv_t initial = { { 0x037f, 0, 0xffff }, 0x1f80 };
    __haya_fe_write(env == FE_DFL_ENV ? &initial : env, 0);
    return 0;
}

int feholdexcept(fenv_t *saved) {
    __haya_fe_read(saved);
    fenv_t env = *saved;
    env.__x87[CW] |= HW_EXCEPT;
    env.__x87[SW] &= ~(SUMMARY | STACK_FAULT | HW_EXCEPT);
    env.__mxcsr = (env.__mxcsr & ~HW_EXCEPT) | (HW_EXCEPT << 7);
    __haya_fe_write(&env, 0);
    return 0;
}

int fetestexcept(int mask) {
    Status s;
    __haya_fe_status(&s);
    return (s.status | s.mxcsr) & mask & FE_ALL_EXCEPT;
}

int fegetexceptflag(fexcept_t *flags, int mask) {
    *flags = fetestexcept(mask);
    return 0;
}

int fesetexceptflag(const fexcept_t *flags, int mask) {
    mask &= FE_ALL_EXCEPT;
    fenv_t env;
    __haya_fe_read(&env);
    /* Restoring flags must not raise exceptions. Clear the selected x87
       flags and record them only in MXCSR, where sticky bits never trap. */
    env.__x87[SW] &= ~(mask | SUMMARY | ((mask & FE_INVALID) ? STACK_FAULT : 0));
    env.__mxcsr = (env.__mxcsr & ~mask) | (*flags & mask);
    __haya_fe_write(&env, 0);
    return 0;
}

int feclearexcept(int mask) {
    fexcept_t empty = 0;
    return fesetexceptflag(&empty, mask);
}

int feraiseexcept(int mask) {
    mask &= FE_ALL_EXCEPT;
    if (mask) {
        fenv_t env;
        __haya_fe_read(&env);
        /* FWAIT delivers unmasked exceptions before this function returns.
           Masked exceptions only need a sticky bit. */
        env.__mxcsr |= mask;
        env.__x87[SW] |= mask & ~env.__x87[CW];
        __haya_fe_write(&env, 1);
    }
    return 0;
}

int feupdateenv(const fenv_t *env) {
    int pending = fetestexcept(FE_ALL_EXCEPT);
    fesetenv(env);
    return feraiseexcept(pending);
}

int fegetround(void) {
    Status s;
    __haya_fe_status(&s);
    return s.control & ROUND;
}

int fesetround(int mode) {
    if (mode & ~ROUND) return -1;
    fenv_t env;
    __haya_fe_read(&env);
    env.__x87[CW] = (env.__x87[CW] & ~ROUND) | mode;
    env.__mxcsr = (env.__mxcsr & ~(ROUND << 3)) | (mode << 3);
    __haya_fe_write(&env, 0);
    return 0;
}

int fegetexcept(void) {
    Status s;
    __haya_fe_status(&s);
    return ~s.control & FE_ALL_EXCEPT;
}

static int traps(int mask, int enable) {
    fenv_t env;
    __haya_fe_read(&env);
    int previous = ~env.__x87[CW] & FE_ALL_EXCEPT;
    mask &= FE_ALL_EXCEPT;
    int bits = enable ? 0 : mask;
    env.__x87[CW] = (env.__x87[CW] & ~mask) | bits;
    env.__mxcsr = (env.__mxcsr & ~(mask << 7)) | (bits << 7);
    __haya_fe_write(&env, 0);
    return previous;
}

int feenableexcept(int mask) { return traps(mask, 1); }
int fedisableexcept(int mask) { return traps(mask, 0); }
