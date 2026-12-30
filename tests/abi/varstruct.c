#include "check.h"
#include <stdarg.h>

typedef struct { long i; double d; } Mixed;
typedef struct { float v[3]; } Triple;
typedef struct { long a, b, c; } Large;
typedef struct { long i, j; } Pair;
int scan(int, ...);

#ifdef ABI_CALLER
int main(void)
{
    Mixed reg = { -29, 1.25 };
    Triple triple = {{ 13.5f, -0.25f, 47.0f }};
    Large big = { 3, -8, 15 };
    Pair spill = { -999, 513 };
    Mixed mem = { 123, -8.75 };
    CHECK(scan(91, reg, triple, big, 1L, 2L, 3L, spill, 4L, mem, 8.25, 5L));
    return 0;
}
#else
int scan(int key, ...)
{
    va_list args;
    va_start(args, key);
    Mixed reg = va_arg(args, Mixed);
    Triple triple = va_arg(args, Triple);
    Large big = va_arg(args, Large);
    long a = va_arg(args, long);
    long b = va_arg(args, long);
    long c = va_arg(args, long);
    /* Only one GP register remains. Pair goes to memory, then d uses r9. */
    Pair spill = va_arg(args, Pair);
    long d = va_arg(args, long);
    /* No GP registers remain. Mixed goes to memory, then x uses xmm3. */
    Mixed mem = va_arg(args, Mixed);
    double x = va_arg(args, double);
    long e = va_arg(args, long);
    va_end(args);
    return key == 91 && reg.i == -29 && reg.d == 1.25 &&
           triple.v[0] == 13.5f && triple.v[1] == -0.25f && triple.v[2] == 47 &&
           big.a == 3 && big.b == -8 && big.c == 15 &&
           a == 1 && b == 2 && c == 3 && d == 4 && e == 5 &&
           spill.i == -999 && spill.j == 513 && mem.i == 123 &&
           mem.d == -8.75 && x == 8.25;
}
#endif
