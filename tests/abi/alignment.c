#include "check.h"

/* Trailing padding alone occupies no GP or SSE register. */
typedef struct { _Alignas(16) long n; } Count;
typedef struct { _Alignas(16) double x; } Scale;

Count combine(Count, long, Scale, double);
Scale stacked(long, long, long, long, long, long, long, Count, long, Scale);

#ifdef ABI_CALLER
int main(void)
{
    CHECK(sizeof(Count) == 16 && _Alignof(Count) == 16);
    CHECK(sizeof(Scale) == 16 && _Alignof(Scale) == 16);
    Count n = { 23 };
    Scale f = { -3.5 };
    Count result = combine(n, 71, f, 9.125);
    CHECK(result.n == 94);
    Scale value = stacked(1, 2, 3, 4, 5, 6, 7, n, 8, f);
    CHECK(value.x == 55.5);
    return 0;
}
#else
Count combine(Count n, long k, Scale f, double x)
{
    if (f.x == -3.5 && x == 9.125) n.n += k;
    return n;
}

/* Count is on the stack after one eight-byte slot and a padding slot.
   The final Scale is still passed in xmm0. */
Scale stacked(long a, long b, long c, long d, long e, long f, long g,
              Count n, long h, Scale scale)
{
    scale.x += a+b+c+d+e+f+g+n.n+h;
    return scale;
}
#endif
