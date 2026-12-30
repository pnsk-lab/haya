#include "check.h"

typedef long (*Mix)(signed char, unsigned char, short, unsigned short,
                    unsigned, long *, long long, unsigned long long);
Mix get_mix(void);
signed char narrow(int);
unsigned short widen(int);
_Bool truth(unsigned long);
long relay(long (*)(long, long, long, long, long, long, long), long);

#ifdef ABI_CALLER
static long seventh(long a, long b, long c, long d, long e, long f, long g)
{
    return a + 2*b + 3*c + 4*d + 5*e + 6*f + 7*g;
}

int main(void)
{
    long saved = 0;
    Mix mix = get_mix();
    long answer = mix(-121, 248, -28000, 64001, 4294967294u, &saved,
                      -0x123456789abcLL, 0xfedcba9876543210ULL);
    CHECK(answer == 0x7123456789abcdefL);
    CHECK(saved == -0x123456789abcL);
    CHECK(narrow(1) == -119);
    CHECK(widen(1) == 60001);
    CHECK(truth(0x100000000UL) == 1);
    CHECK(truth(0) == 0);
    CHECK(relay(seventh, 7) == 140);
    return 0;
}
#else
static long collect(signed char a, unsigned char b, short c, unsigned short d,
                    unsigned e, long *dst, long long f, unsigned long long g)
{
    if (a != -121 || b != 248 || c != -28000 || d != 64001 ||
        e != 4294967294u || g != 0xfedcba9876543210ULL)
        return -1;
    *dst = f;
    return 0x7123456789abcdefL;
}

Mix get_mix(void) { return collect; }
signed char narrow(int x) { return x - 120; }
unsigned short widen(int x) { return x + 60000; }
_Bool truth(unsigned long x) { return x; }

long relay(long (*fn)(long, long, long, long, long, long, long), long x)
{
    /* One stack argument in the callback, two in collect. */
    return fn(1, 2, 3, 4, 5, 6, x);
}
#endif
