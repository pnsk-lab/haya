#include <limits.h>
#include <stdint.h>

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

struct widths {
    signed one : 1;
    unsigned seven : 7;
    signed long wide : 57;
};

_Static_assert(__builtin_add_overflow_p(UINT64_MAX, 1, (uint64_t)0), "carry");
_Static_assert(!__builtin_sub_overflow_p(0u, 1u, 0), "signed result");
_Static_assert(__builtin_mul_overflow_p(INT64_MIN, -1, 0L), "signed product");
_Static_assert(!__builtin_mul_overflow_p(INT64_MIN, -1, 0UL), "unsigned product");

static long output;
static int calls[3];
static long first(void) { ++calls[0]; return LONG_MIN; }
static unsigned long second(void) { ++calls[1]; return 2; }
static long *dest(void) { ++calls[2]; return &output; }

static int checked(int a, int b, int *p) {
    return __builtin_sadd_overflow(a, b, p);
}

int main(void) {
    volatile int imax = INT_MAX, imin = INT_MIN;
    volatile long min = LONG_MIN;
    volatile unsigned long max = ULONG_MAX;
    int i;
    CHECK(checked(imax, 1, &i) && i == INT_MIN);
    CHECK(!checked(imin, imax, &i) && i == -1);
    CHECK(__builtin_ssub_overflow(imin, 1, &i) && i == INT_MAX);
    CHECK(__builtin_smul_overflow(imin, -1, &i) && i == INT_MIN);
    CHECK(!__builtin_sub_overflow(0u, 3u, &i) && i == -3);

    unsigned long ul;
    CHECK(__builtin_uaddl_overflow(max, 1, &ul) && ul == 0);
    CHECK(__builtin_usubl_overflow(0, 1, &ul) && ul == ULONG_MAX);
    CHECK(__builtin_umull_overflow(max, max, &ul) && ul == 1);
    CHECK(!__builtin_mul_overflow(min, -1, &ul) && ul == (1UL << 63));
    CHECK(!__builtin_add_overflow(max, min, &output) && output == LONG_MAX);
    CHECK(__builtin_sub_overflow(max, LONG_MIN, &ul) && ul == LONG_MAX);
    CHECK(__builtin_mul_overflow(max, -1, &output) && output == 1);
    CHECK(__builtin_mul_overflow(first(), second(), dest()) && output == 0);
    CHECK(calls[0] == 1 && calls[1] == 1 && calls[2] == 1);

    /* The immediate can be sign-extended even for unsigned arithmetic.
       The destination may alias an operand. */
    unsigned long long ull = 1;
    CHECK(__builtin_uaddll_overflow(ull, ULLONG_MAX, &ull) && ull == 0);
    CHECK(__builtin_usubll_overflow(ull, 0xffffffffULL, &ull) &&
          ull == ULLONG_MAX - 0xfffffffeULL);
    long long ll;
    CHECK(__builtin_smulll_overflow(min, -1, &ll) && ll == LLONG_MIN);

    signed char c;
    unsigned char pair[2] = {0, 7};
    short s;
    int at = 0;
    CHECK(__builtin_mul_overflow((signed char)-128, (signed char)-1, &c) && c == -128);
    CHECK(__builtin_mul_overflow((short)-32768, (short)-1, &s) && s == SHRT_MIN);
    CHECK(__builtin_add_overflow((unsigned char)255, 2, &pair[at++]));
    CHECK(at == 1 && pair[0] == 1 && pair[1] == 7);
    CHECK(!__builtin_mul_overflow(imin, 0, &c) && c == 0);
    CHECK(__builtin_add_overflow(max, 2, &c) && c == 1);
    CHECK(__builtin_sub_overflow(imin, max, &s) && s == 1);

    struct widths w = {0};
    volatile int zero = 0;
    CHECK(!__builtin_sub_overflow_p(zero, 1, w.one));
    CHECK(__builtin_add_overflow_p(zero, 1, w.one));
    CHECK(!__builtin_add_overflow_p(zero, 127, w.seven));
    CHECK(__builtin_add_overflow_p(zero, 128, w.seven));
    CHECK(!__builtin_sub_overflow_p(zero, 1UL << 56, w.wide));
    CHECK(__builtin_add_overflow_p(zero, 1UL << 56, w.wide));
    CHECK(__builtin_mul_overflow_p(min, -1, output++));
    CHECK(output == 1);
    struct widths fields[2] = {{0}};
    CHECK(__builtin_add_overflow_p(zero, 1, fields[at++].one));
    CHECK(at == 2);
    return 0;
}
