#include "check.h"
#include <stdarg.h>

long double aligned(long, long, long, long, long, long, long, long double, long);
long double variadic(int, ...);
typedef struct { long double x; } Box;
Box adjust(Box);

#ifdef ABI_CALLER
int main(void)
{
    CHECK(sizeof(long double) == 16 && _Alignof(long double) == 16);
    /* 1 + 2^-60 is representable in x87 extended precision. */
    long double delta = 1.0L / 1152921504606846976.0L;
    long double one = 1.0L + delta;
    CHECK(one > 1.0L);
    CHECK(aligned(1, 2, 3, 4, 5, 6, 7, one, 8) == delta);
    CHECK(variadic(1, 2, 3, 4, 5, 6, 7, 8.25L, 9) == 45.25L);
    Box b = { 13.5L };
    Box c = adjust(b);
    CHECK(c.x == 15.75L);
    return 0;
}
#else
/* An odd number of stack slots precedes a 16-byte-aligned long double. */
long double aligned(long a, long b, long c, long d, long e, long f,
                    long g, long double x, long h)
{
    if (a+b+c+d+e+f+g+h != 36) return -1;
    return x - 1.0L;
}

long double variadic(int first, ...)
{
    va_list args;
    va_start(args, first);
    long double sum = first;
    for (int i = 0; i < 6; ++i) sum += va_arg(args, int);
    sum += va_arg(args, long double);
    sum += va_arg(args, int);
    va_end(args);
    return sum;
}

Box adjust(Box b)
{
    b.x += 2.25L;
    return b;
}
#endif
