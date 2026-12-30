#include <stdarg.h>
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct Small { int a, b; };
struct Mixed { double f; long i; };
struct Big { long a, b, c; };

static double consume(int count, ...)
{
    va_list ap;
    va_start(ap, count);
    double total = 0;
    for (int i = 0; i < count; ++i) {
        struct Small x = va_arg(ap, struct Small);
        struct Mixed y = va_arg(ap, struct Mixed);
        struct Big z = va_arg(ap, struct Big);
        total += x.a + x.b + y.f * y.i + z.a + z.b + z.c;
    }
    int tail = va_arg(ap, int);
    va_end(ap);
    return total + tail;
}

int main(void)
{
    struct Small a = { 1, 2 };
    struct Mixed b = { 2.5, 3 };
    struct Big c = { 4, 5, 6 };
    CHECK(consume(1, a, b, c, 1) == 26.5);
    CHECK(consume(3, a, b, c, a, b, c, a, b, c, -1) == 75.5);
    return 0;
}
