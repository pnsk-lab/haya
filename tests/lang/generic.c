#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
#define KIND(x) _Generic((x), int: 1, unsigned: 2, long: 3, long long: 4, \
                         int *: 5, const int *: 6, default: 7)

typedef long Counter;
typedef int Fn(int);

static int twice(int x) { return x * 2; }

_Static_assert(KIND(1) == 1, "integer literal");
_Static_assert(KIND(1L) == 3, "long literal");
_Static_assert(KIND(1LL) == 4, "long long literal");

int main(void)
{
    int n = 3;
    const int *p = &n;
    Counter c = 0;
    CHECK(KIND(n++) == 1 && n == 3);
    CHECK(KIND(1U) == 2 && KIND(c) == 3);
    CHECK(KIND(&n) == 5 && KIND(p) == 6);
    CHECK(KIND((void *)p) == 7);
    CHECK(KIND(n + 1U) == 2);
    CHECK(KIND((unsigned char)255 + 1) == 1);
    CHECK(_Generic(n, default: ++n, int: 9) == 9 && n == 3);
    CHECK(_Generic(&twice, Fn *: twice, default: twice)(8) == 16);
    int other = 8;
    _Generic(1L, int: other, Counter: n) = 11;
    CHECK(n == 11 && other == 8);
    return 0;
}
