#include <stdio.h>

#define INLINE static inline __attribute__((always_inline))
static unsigned inputs, taken, cleanups, calls;

static unsigned argument(unsigned n)
{
    inputs++;
    return n;
}

/* The early and late constant returns feed opposite arms of the caller. */
INLINE _Bool guard(unsigned n, unsigned *p)
{
    if (n & 1) return 0;
    asm volatile ("addl $3,%0" : "+m"(*p) :: "cc");
    ++taken;
    return 1;
}

INLINE _Bool inverted(unsigned n, unsigned *p)
{
    if (n & 1) { return 1; }
    asm goto ("addl $9,%0; testl $2,%1; jnz %l[skip]"
              : "+&r"(*p) : "r"(n) : "cc" : skip);
    *p ^= 29;
skip:
    ++taken;
    return 0;
}

/* These guards also exercise the general inlining path. */
INLINE _Bool from_vla(unsigned n, unsigned *p)
{
    if (n & 1) return 0;
    unsigned k = n % 37 + 1;
    volatile unsigned slots[k];
    slots[k - 1] = n;
    *p += slots[k - 1];
    ++taken;
    return 1;
}

INLINE _Bool counted(unsigned n)
{
    if (n & 1) return (++calls, 0);
    return (++calls, 1);
}

static void finalize(unsigned *p)
{
    cleanups += *p;
}

INLINE _Bool cleaned(unsigned n)
{
    if (n & 1) return 0;
    unsigned token __attribute__((cleanup(finalize))) = (n & 7) + 1;
    return 1;
}

int main(void)
{
    unsigned state = 1234;
    for (unsigned i = 0; i != 1024; ++i) {
        unsigned k = (i % 19) + 1;
        volatile unsigned outer[k];
        outer[k - 1] = i;
        if (!guard(argument(i), &state)) {
            volatile unsigned local[k];
            local[0] = i + 10;
            state += local[0];
        } else {
            state ^= outer[k - 1];
        }
        if ((int)!!inverted(argument(i), &state))
            state *= 11;
        if (counted(i)) state += 3;
        if (cleaned(i)) state += 17;
        if (!from_vla(argument(i), &state)) continue;
        state += outer[k - 1];
    }
    if (inputs != 3072 || taken != 1536 || calls != 1024 || cleanups != 2048)
        return 1;
    printf("%u\n", state);
    return 0;
}
