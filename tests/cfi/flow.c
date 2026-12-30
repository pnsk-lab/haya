/* Calls which cannot return and branches cannot fall into an epilogue.
   The label in the loop remains an entry point even when the previous
   statement has transferred control. */
extern _Noreturn void leave_now(int);
extern void stop_now(void) __attribute__((__noreturn__));

void spin(void) {
    while (1) { }
}

void stop_or_leave(int x) {
    _Alignas(64) volatile int slot[2];
    slot[0] = x;
    if (slot[0]) stop_now();
    else leave_now(x);
}

void trap_or_stop(int x) {
    if (x) __builtin_trap();
    stop_now();
}

int escape(int x) {
    if (x > 0) goto inside;
    for (;;) {
        if (!x) break;
        leave_now(x);
inside:
        if (--x == 3) return 17;
    }
    return x;
}

#ifdef RUN
#include <stdlib.h>
_Noreturn void leave_now(int x) { exit(x); }
void stop_now(void) { exit(77); }
int main(void) {
    return escape(0) != 0 || escape(1) != 0 || escape(4) != 17;
}
#endif
