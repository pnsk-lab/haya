/* A statement expression may leave its enclosing function. A direct
   jump can also bypass an apparent unconditional stop in a later block. */
#include <setjmp.h>

static jmp_buf state;

static __attribute__((noinline)) int from_argument(int x) {
    if (x)
        (void)({ if (x > 1) return 7; 0; });
    __builtin_trap();
}

static __attribute__((noinline)) void via_entry(void) {
    goto target;
    do {
        __builtin_trap();
    target:
        ;
    } while (0);
}

static __attribute__((noinline)) int may_return(int x) {
    if (x) return 21;
    __builtin_trap();
}

static __attribute__((noinline)) int throws(int x) {
    if (x) longjmp(state, x);
    __builtin_trap();
}

static __attribute__((noinline)) int wrapper(int x) {
    int value = throws(x);
    return value;
}

int main(void) {
    via_entry();
    if (from_argument(3) != 7 || may_return(1) != 21)
        return 1;
    switch (setjmp(state)) {
    case 0: return wrapper(42);
    case 42: return 0;
    default: return 2;
    }
}
