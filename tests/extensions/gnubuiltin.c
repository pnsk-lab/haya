/* Intentionally header-free. Freestanding code can supply a va_list typedef
   and use the GNU builtins even when standard include paths are disabled. */
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
#define UMAX 18446744073709551615ULL
#define SMIN (-9223372036854775807LL - 1)
struct bits { signed x : 5; unsigned y : 7; };
struct span { int tag; char bytes[8]; int tail; };

_Static_assert(sizeof(__builtin_va_list) == 24, "SysV va_list");
_Static_assert(__builtin_types_compatible_p(__int128_t, __int128), "signed alias");
_Static_assert(__builtin_types_compatible_p(__uint128_t, unsigned __int128), "unsigned alias");
_Static_assert(__builtin_choose_expr((__uint128_t)1 << 90, 1, 0), "wide truth value");
_Static_assert(__builtin_mul_overflow_p(UMAX, UMAX, 0ULL), "wide product");
_Static_assert(!__builtin_mul_overflow_p(UMAX, 0, 0), "zero product");
_Static_assert(!__builtin_add_overflow_p(UMAX, SMIN, 0LL), "mixed signedness");
_Static_assert(__builtin_sub_overflow_p(SMIN, 1, 0LL), "negative overflow");
_Static_assert(!__builtin_sub_overflow_p(0ULL, 1, (signed char)0), "negative result");
_Static_assert(__builtin_add_overflow_p(15, 1, ((struct bits *)0)->x), "signed width");
_Static_assert(!__builtin_add_overflow_p(126, 1, ((struct bits *)0)->y), "unsigned width");
_Static_assert(__builtin_ffs(0) == 0 && __builtin_ffsll(1LL << 55) == 56, "first set bit");
_Static_assert(__builtin_ffsll(SMIN) == 64 && __builtin_ffs(-8) == 4, "signed first set bit");
_Static_assert(__builtin_isdigit('3') && !__builtin_isdigit(-1), "digit");
_Static_assert(__builtin_constant_p((const char *)"string"), "converted literal");

static int total(int count, ...) {
    __builtin_va_list args, copy;
    __builtin_va_start(args, count);
    __builtin_va_copy(copy, args);
    int sum = 0;
    while (count--) {
        int value = __builtin_va_arg(args, int);
        if (value != __builtin_va_arg(copy, int))
            return -1;
        sum += value;
    }
    __builtin_va_end(copy);
    __builtin_va_end(args);
    return sum;
}

__attribute__((noinline)) static int addresses(void) {
    void *frame = __builtin_frame_address(0);
    void *pc = __builtin_return_address(0);
    return frame && pc && __builtin_extract_return_addr(__builtin_frob_return_addr(pc)) == pc;
}

int main(void) {
    struct span s;
    CHECK(__builtin_object_size(&s, 0) == sizeof(s));
    CHECK(__builtin_object_size(&s.bytes[2], 0) == sizeof(s) - 6);
    CHECK(__builtin_object_size(&s.bytes[2], 1) == 6);
    CHECK(__builtin_object_size(&s.bytes[2], 3) == 6);
    CHECK(__builtin_object_size("abc", 0) == 4);
    int grid[2][3];
    CHECK(__builtin_object_size(&grid[0][0], 1) == sizeof(grid[0]));
    CHECK(__builtin_object_size(&grid[0][1], 0) == sizeof(grid) - sizeof(int));
    int i = 1;
    CHECK(__builtin_object_size(s.bytes + i++, 0) == (unsigned long)-1);
    CHECK(__builtin_object_size(s.bytes + i++, 2) == 0 && i == 1);
    CHECK(__builtin_expect_with_probability(i++, 1, 0.75) == 1 && i == 2);
    CHECK(__builtin_add_overflow_p(255, 1, (unsigned char)i++) && i == 3);

    _Alignas(32) int values[8];
    int *p = __builtin_assume_aligned(values, 32);
    CHECK(p == values);
    __builtin_prefetch(p++, 0, 3);
    __builtin_prefetch(p++, 1, 1);
    CHECK(p == values + 2);

    volatile long word = 1L << 46;
    CHECK(__builtin_ffsl(word) == 47);
    CHECK(__builtin_ffsll(-word) == 47);
    CHECK(__builtin_ffs(i++) == 1 && i == 4);
    volatile long long bits = 0;
    CHECK(__builtin_ffsll(bits) == 0 && __builtin_ffs((int)bits) == 0);
    for (int shift = 0; shift < 64; ++shift) {
        bits = (long long)(1ULL << shift);
        CHECK(__builtin_ffsll(bits) == shift + 1);
        CHECK(__builtin_ffs((int)bits) == (shift < 32 ? shift + 1 : 0));
    }
#ifdef __OPTIMIZE__
    extern void missing_ffs_fold(void);
    unsigned mask = 0x7800;
    if (__builtin_ffsll(mask) != 12 ||
        ((mask + (1ULL << (__builtin_ffsll(mask) - 1))) & 0x7fff))
        missing_ffs_fold();
#endif
    CHECK(__builtin_isdigit('0' + i++));
    CHECK(!__builtin_isdigit('z') && i == 5);
    CHECK(addresses());
    CHECK(total(7, 3, 6, 9, 12, 15, 18, 21) == 84);
    return 0;
}
