#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static const long double unit = 0x1p-63L;

static long double adjust(long double a, int b, long double c)
{
    return a * b + c;
}

int main(void)
{
    CHECK(sizeof(long double) == 16 && _Alignof(long double) == 16);
    long double a = 1.0L + unit;
    CHECK(a > 1.0L && a - 1.0L == unit);
    CHECK(adjust(1.5L, 3, -2.0L) == 2.5L);
    CHECK(adjust(a, 1, -1.0L) == unit);
    long double b = 123.75L;
    CHECK((int)b == 123 && (long)(-b) == -123);
    CHECK((double)(b / 3.0L) == 41.25);
    CHECK((b -= 1.25L) == 122.5L);
    CHECK((_Bool)b && !0.0L);
    unsigned long all = ~0UL;
    long double exact = all;
    CHECK(exact == 0x1.fffffffffffffffep+63L);
    CHECK((unsigned long)exact == all);
    return 0;
}
