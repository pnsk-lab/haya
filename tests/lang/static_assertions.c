#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

_Static_assert(1 + 2 * 3 == 7, "precedence");
_Static_assert((0U - 1) == 4294967295U, "wrap");
_Static_assert(-11 / 3 == -3 && -11 % 3 == -2, "truncation");
_Static_assert((unsigned short)-2 == 65534, "narrow");
_Static_assert(sizeof(int[2][3]) == 24, "array size");
_Static_assert(sizeof(1 ? 2U : 3L) == 8, "usual conversions");
_Static_assert(!0 && !(!1), "logical negation");
_Static_assert((1UL << 63) > (1UL << 62), "unsigned comparison");
_Static_assert((unsigned long)-1 >> 60 == 15, "logical shift");

struct Limits {
    _Static_assert(sizeof(long) == 8, "LP64");
    int digits[sizeof(short) * 2];
};

enum { N = sizeof(struct Limits) / sizeof(int), M = (N > 2 ? N : 2) };
static int items[M] = { 1, 2, 3, 4 };

int main(void)
{
    _Static_assert(sizeof items == 16, "array bound");
    CHECK(N == 4 && items[M - 1] == 4);
    return 0;
}
