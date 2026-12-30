#include <stdarg.h>
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int sum_copy(int count, va_list inputs)
{
    va_list copy;
    va_copy(copy, inputs);
    int total = 0;
    for (int i = 0; i < count; ++i)
        total += va_arg(copy, int);
    va_end(copy);
    return total;
}

static int sum_twice(int count, ...)
{
    va_list args;
    va_start(args, count);
    int total = sum_copy(count, args);
    for (int i = 0; i < count; ++i)
        total += va_arg(args, int);
    va_end(args);
    return total;
}

static long promoted(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int ch = va_arg(ap, int);
    int s = va_arg(ap, int);
    int b = va_arg(ap, int);
    long high = va_arg(ap, long);
    int *p = va_arg(ap, int *);
    const char *name = va_arg(ap, const char *);
    va_end(ap);
    return n + ch + s + b + high + *p + name[0];
}

int main(void)
{
    CHECK(sum_twice(0) == 0);
    CHECK(sum_twice(3, -1, 2, 4) == 10);
    CHECK(sum_twice(10, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10) == 110);
    signed char ch = -5;
    unsigned short s = 60000;
    _Bool b = 1;
    int v = 9;
    const char *name = "A";
    CHECK(promoted(2, ch, s, b, 5000000000L, &v, name) == 5000060072L);
    return 0;
}
