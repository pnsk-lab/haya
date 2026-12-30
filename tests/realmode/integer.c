/* Exercise the complete 32-bit backend without a C library or libgcc. */
#define REQUIRE(e) do { if (!(e)) return __LINE__; } while (0)
typedef unsigned long long U64;
typedef long long I64;

static volatile U64 x = 0xfedcba9876543210ULL, y = 0x102030409ULL;
static volatile unsigned shift = 35;
static volatile unsigned mask = 0x80000001;
static volatile I64 z = -0x123456789abcdefLL;

/* The callback is reachable only through a static table inside a function
   that itself becomes live while deferred definitions are emitted. */
static volatile int invoked;
static void increment(void) { invoked++; }
static void invoke(unsigned i) {
    static void (*table[])(void) = { increment };
    table[i]();
}

static int select_signed(I64 k) {
    switch (k) {
    case -0x200000001LL ... -0xfffffff0LL: return 1;
    case -9 ... 3: return 2;
    case 0x200000001LL ... 0x200000004LL: return 3;
    case 0x4000000000000000LL: return 4;
    default: return 0;
    }
}

static int select_unsigned(U64 k) {
    switch (k) {
    case 0xfffffff0ULL ... 0x100000001ULL: return 1;
    case 0xfffffffffffffff0ULL ... 0xffffffffffffffffULL: return 2;
    default: return 0;
    }
}

static int dispatch(unsigned code) {
    static void *steps[] = { &&even, &&odd };
    goto *steps[code & 1];
even:
    return 14;
odd:
    return 21;
}

struct __attribute__((packed)) fields {
    unsigned char head : 5;
    I64 delta : 63;
    unsigned tail : 9;
};

int main(void) {
    REQUIRE(sizeof(long) == 4 && sizeof(void *) == 4);
    invoke(0);
    REQUIRE(invoked == 1);
    REQUIRE(x / y == 0xfcdffffc && x % y == 0x1a804234);
    REQUIRE(x / (x - 1) == 1 && x % (x - 1) == 1);
    REQUIRE(x * y == 0x3fb72ea62fee0290ULL);
    REQUIRE(x + y == 0xfedcba9978573619ULL);
    REQUIRE(x - y == 0xfedcba9774512e07ULL);
    REQUIRE(x >> shift == 0x1fdb9753);
    REQUIRE(((x << 17) ^ (x >> 7)) == 0x74cd55dd54cca864ULL);
    REQUIRE(z / -0x12345 == 0x100005b0020LL);
    REQUIRE(z % -0x12345 == -0x654fLL);
    REQUIRE(z < -1 && (U64)z > 1 && (z >> shift) < 0);
    REQUIRE(x > y && !(x < y) && ~x == 0x0123456789abcdefULL);
    REQUIRE(__builtin_bswap64(x) == 0x1032547698badcfeULL);
    REQUIRE(__builtin_bswap32((unsigned)x) == 0x10325476);
    REQUIRE(__builtin_bswap16((unsigned short)x) == 0x1032);
    REQUIRE(__builtin_clzll(y) == 31 && __builtin_ctzll(x) == 4);
    REQUIRE(__builtin_clzll((U64)mask) == 32 && __builtin_ctzll(x << 32) == 36);
    volatile U64 bit = 0;
    REQUIRE(__builtin_ffsll(bit) == 0 && __builtin_ffsl(bit) == 0);
    for (unsigned pos = 0; pos < 64; ++pos) {
        bit = (U64)1 << pos;
        REQUIRE(__builtin_ffsll(bit) == (int)pos + 1);
        REQUIRE(__builtin_ffs((int)bit) == (pos < 32 ? (int)pos + 1 : 0));
    }
    REQUIRE(__builtin_popcountll(x) == 32 && __builtin_popcount(mask) == 2);
    unsigned out;
    REQUIRE(__builtin_mul_overflow(mask, 2, &out) && out == 2);
    REQUIRE(!__builtin_add_overflow(mask, -2, &out) && out == 0x7fffffff);
    REQUIRE(__builtin_sub_overflow(0, mask, &out) && out == 0x7fffffff);
    REQUIRE(__builtin_add_overflow_p(mask, 3, (short)0));
    volatile U64 max = ~0ULL;
    volatile I64 min = -0x7fffffffffffffffLL - 1;
    U64 u;
    I64 s;
    REQUIRE(__builtin_mul_overflow(max, max, &u) && u == 1);
    REQUIRE(__builtin_mul_overflow(x, y, &u) && u == 0x3fb72ea62fee0290ULL);
    REQUIRE(!__builtin_mul_overflow(min, -1, &u) && u == 1ULL << 63);
    REQUIRE(__builtin_smulll_overflow(min, -1, &s) && s == min);
    REQUIRE(!__builtin_add_overflow(max, min, &s) && s == 0x7fffffffffffffffLL);
    REQUIRE(__builtin_sub_overflow(0, max, &s) && s == 1);
    REQUIRE(__builtin_sub_overflow(max, min, &out) && out == ~0U);
    REQUIRE(__builtin_add_overflow(max, 1, &u) && !u);
    struct { signed long long tiny : 1, middle : 33, large : 63; } widths;
    REQUIRE(!__builtin_sub_overflow_p(max, max, widths.tiny));
    REQUIRE(__builtin_add_overflow_p(mask, mask, widths.middle));
    REQUIRE(__builtin_mul_overflow_p(min, -1, widths.large));
    struct fields f = {17, 0, 511};
    f.delta = z;
    REQUIRE(f.delta++ == z && f.delta == z+1);
    REQUIRE(f.head == 17 && f.tail == 511);
    REQUIRE(select_signed(-0x1ffffffffLL) == 1 && select_signed(-4) == 2);
    REQUIRE(select_signed(4) == 0 && select_signed(0x200000004LL) == 3);
    REQUIRE(select_signed(0x4000000000000000LL) == 4);
    REQUIRE(select_unsigned(~0ULL) == 2 && select_unsigned(0x100000000ULL) == 1);
    REQUIRE(select_unsigned(0x100000002ULL) == 0 && select_unsigned(0) == 0);
    REQUIRE(dispatch(shift) == 21 && dispatch(shift-1) == 14);
    int calls = 0;
    REQUIRE((mask && ++calls) || ++calls);
    REQUIRE(calls == 1);
    int bias = 7;
    REQUIRE(bias + ({ unsigned *p = __builtin_alloca(shift); *p = mask; *p; }) == 0x80000008u);
    signed char small = -7;
    REQUIRE((small & 0x100) && !(small & 4));
    REQUIRE((x & (1ULL << 63)) && (mask & 0x80000000U));
    int sum = 0;
    for (int i = 1; i <= 4096; i++) {
        int n = (i & 15) + 1;
        volatile int a[n];
        a[n-1] = i;
        if (i % 2) continue;
        sum += a[n-1];
    }
    REQUIRE(sum == 2048 * 2049);
    return 0;
}
