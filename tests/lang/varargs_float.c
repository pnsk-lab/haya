#include <stdarg.h>
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static double sum(double initial, int count, ...)
{
    va_list args;
    va_start(args, count);
    for (int i = 1; i <= count; ++i)
        initial += i * va_arg(args, double);
    va_end(args);
    return initial;
}

static double pairs(int count, ...)
{
    va_list ap;
    va_start(ap, count);
    double result = 0;
    for (int i = 0; i < count; ++i) {
        int a = va_arg(ap, int);
        double b = va_arg(ap, double);
        result += a * b;
    }
    va_end(ap);
    return result;
}

int main(void)
{
    float half = 0.5f;
    CHECK(sum(1.5, 3, half, 2.0, 4.0f) == 18.0);
    CHECK(sum(-1.0, 10, 1., 2., 3., 4., 5., 6., 7., 8., 9., 10.) == 384.0);
    CHECK(pairs(10, 1, .5, 2, 1., 3, 1.5, 4, 2., 5, 2.5,
                6, 3., 7, 3.5, 8, 4., 9, 4.5, 10, 5.) == 192.5);
    return 0;
}
