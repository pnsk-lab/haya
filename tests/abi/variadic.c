#include "check.h"
#include <stdarg.h>

typedef int (*Read)(int, double, ...);
Read get_reader(void);
int overflow(int, int, int, int, int, int, int, int, ...);

#ifdef ABI_CALLER
int main(void)
{
    int anchor = 42;
    Read read = get_reader();
    int rc = read(17, 0.5, (signed char)-5, 1.25f, (unsigned short)61500,
                  &anchor, -8000000000L, 0xfedcba9876543210ULL, 123, 2.5,
                  3.5, 4.5, 5.5, 6.5, 7.5, 8.5, 9.5, 901L);
    if (rc) return rc;
    CHECK(overflow(1, 2, 3, 4, 5, 6, 7, 8, 0x123456789abL, -17));
    return 0;
}
#else
static int consume(va_list args)
{
    CHECK(va_arg(args, int) == -5);
    CHECK(va_arg(args, double) == 1.25);
    CHECK(va_arg(args, int) == 61500);
    CHECK(*va_arg(args, int *) == 42);
    CHECK(va_arg(args, long) == -8000000000L);
    CHECK(va_arg(args, unsigned long long) == 0xfedcba9876543210ULL);
    /* The integer stream spills first, then the floating stream. */
    CHECK(va_arg(args, int) == 123);
    for (int i = 2; i <= 9; ++i)
        CHECK(va_arg(args, double) == i + 0.5);
    CHECK(va_arg(args, long) == 901L);
    return 0;
}

static int verify(int key, double scale, ...)
{
    CHECK(key == 17 && scale == 0.5);
    va_list args, copy;
    va_start(args, scale);
    va_copy(copy, args);
    int first = consume(copy);
    va_end(copy);
    int second = consume(args);
    va_end(args);
    return first ? first : second;
}

Read get_reader(void) { return verify; }

int overflow(int a, int b, int c, int d, int e, int f, int g, int h, ...)
{
    /* The last two named arguments occupy stack slots before the varargs. */
    va_list args;
    va_start(args, h);
    long x = va_arg(args, long);
    int y = va_arg(args, int);
    va_end(args);
    return a+b+c+d+e+f+g+h == 36 && x == 0x123456789abL && y == -17;
}
#endif
