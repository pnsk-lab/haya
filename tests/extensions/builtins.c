#include <math.h>
#include <stddef.h>
#include <stdatomic.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

struct matrix {
    char tag;
    unsigned short rows[3][4];
};

_Static_assert(offsetof(struct matrix, rows[2][3]) == 24, "nested member offset");
_Static_assert(__builtin_strlen("hi" "\0there") == 2, "embedded NUL");
_Static_assert(__builtin_constant_p(14 * 3), "arithmetic constant");
_Static_assert(__builtin_types_compatible_p(const int [2], int []), "array qualification");
_Static_assert(!__builtin_types_compatible_p(const int *, int *), "pointer targets");
_Static_assert(__builtin_choose_expr(1, 13, 17) == 13, "compile-time selection");
_Static_assert(__builtin_bswap64(0x1234567890abcdefULL) == 0xefcdab9078563412ULL,
               "constant byte swap");

static int calls;
static long double measured(long double x) {
    calls++;
    return x;
}

static memory_order order(void) {
    calls++;
    return memory_order_seq_cst;
}

int main(void) {
    int i = 1;
    CHECK(__builtin_offsetof(struct matrix, rows[i++][2]) == 14 && i == 2);
    CHECK(__builtin_expect(i == 2, 1));
    CHECK(!__builtin_constant_p(i++) && i == 2);

    volatile unsigned word = 0x89abcdefU;
    CHECK(__builtin_bswap32(word) == 0xefcdab89U);
    CHECK(__builtin_bswap16(word) == 0xefcdU);
    CHECK(__builtin_popcount(word) == 20);
    for (i = 0; i < 64; i++) {
        volatile unsigned long long bit = 1ULL << i;
        CHECK(__builtin_popcountll(bit) == 1);
        CHECK(__builtin_clzll(bit) == 63 - i);
        CHECK(__builtin_ctzll(bit) == i);
        CHECK(__builtin_bswap64(bit) == (1ULL << (i ^ 56)));
    }

    CHECK(fpclassify(measured(-0.0L)) == FP_ZERO && calls == 1);
    CHECK(fpclassify(measured(-INFINITY)) == FP_INFINITE && calls == 2);
    CHECK(fpclassify(measured(NAN)) == FP_NAN && calls == 3);
    CHECK(fpclassify(measured(1.0L)) == FP_NORMAL && calls == 4);
    CHECK(fpclassify(measured(0x1p-16445L)) == FP_SUBNORMAL && calls == 5);
    CHECK(isnormal(measured(-1.0L)) && calls == 6);
    CHECK(isunordered(measured(NAN), measured(1.0L)) && calls == 8);
    CHECK(!islessgreater(measured(NAN), measured(1.0L)) && calls == 10);
    CHECK(islessgreater(measured(1.0), measured(2.0)) && calls == 12);
    volatile float small = 0x1p-149f;
    CHECK(fpclassify(small) == FP_SUBNORMAL && !isnormal(small));
    volatile double negative = -0x1p-1074;
    CHECK(fpclassify(negative) == FP_SUBNORMAL);
    CHECK(signbit(negative) && !signbit(__builtin_fabs(negative)));
    CHECK(__builtin_sqrt(4.0) == 2 && __builtin_sqrtf(9.0f) == 3 && __builtin_sqrtl(16.0L) == 4);

    atomic_int n = 0;
    calls = 0;
    atomic_store_explicit(&n, 17, order());
    CHECK(calls == 1);
    CHECK(atomic_load_explicit(&n, order()) == 17 && calls == 2);
    int expected = 23;
    CHECK(!atomic_compare_exchange_strong_explicit(&n, &expected, 87, order(), order()));
    CHECK(expected == 17 && calls == 4);

    char *text = __builtin_alloca(16);
    __builtin_memcpy(text, "abcdef", 7);
    __builtin_memmove(text + 1, text, 7);
    CHECK(__builtin_strlen(text) == 7);
    CHECK(__builtin_memcmp(text, "aabcdef", 8) == 0);
    return 0;
}
