// Differential checks for GNU __int128 on x86-64. Keep each observation
// on its own line so the diff points at the expression that failed.
#include <stdio.h>

typedef __int128 I;
typedef unsigned __int128 U;

#define BIT(n) ((U)1 << (n))
#define UMAX (~(U)0)
#define IMIN ((I)BIT(127))
#define NELTS(a) (sizeof(a) / sizeof((a)[0]))

// Static data tests constant evaluation and both words of ELF initializers.
// The last rows bracket halfway points for float, double and long double.
static const U edge[] = {
    0, 1, 2, 3, BIT(31), BIT(63)-1, BIT(63), BIT(64)-1, BIT(64),
    BIT(64)+1, BIT(64)+5, BIT(65), BIT(126), BIT(127)-1, BIT(127), BIT(127)+1,
    UMAX, UMAX-1, -BIT(64), UMAX/3, UMAX/BIT(35), UMAX << 104,
    BIT(100)+BIT(76)-1, BIT(100)+BIT(76), BIT(100)+BIT(76)+1,
    BIT(100)+BIT(47)-1, BIT(100)+BIT(47), BIT(100)+BIT(47)+1,
    BIT(100)+BIT(36)-1, BIT(100)+BIT(36), BIT(100)+BIT(36)+1
};

static struct {
    unsigned long lo, hi;
    const char *name;
} observations[256];

static void observe(unsigned line, const char *name, U value) {
    observations[line].name = name;
    observations[line].lo = observations[line].lo * 131 + (unsigned long)value;
    observations[line].hi = observations[line].hi * 257 + (unsigned long)(value >> 64);
}

#define TEST(x) observe(__LINE__, #x, (U)(x))

static void arithmetic(U a, U b, unsigned n) {
    TEST(a);
    TEST(~a);
    TEST(-a);
    TEST(a + b);
    TEST(a - b);
    TEST(a * b);
    TEST((a ^ b) + (a | b) - (a & b));
    TEST(a << n);
    TEST(a >> (U)n);
    TEST(((unsigned long)b) << (U)(n & 63));
    TEST((I)a >> n);
    TEST(a < b);
    TEST(a <= b);
    TEST(a > b);
    TEST(a >= b);
    TEST(a == b);
    TEST(a != b);
    TEST((I)a < (I)b);
    TEST((I)a <= (I)b);
    TEST((I)a > (I)b);
    TEST((I)a >= (I)b);
    TEST((I)a < (unsigned long)b);
    TEST((I)a & -35);
    TEST((_Bool)a);
    TEST(!a);
    TEST(a && b);
    TEST(a || b);
    TEST(a ? b : UMAX);
    TEST(a ?: b);

    // Use signed arithmetic only within its representable range.
    I x = (I)a >> 1, y = (I)b >> 1;
    TEST(x + y);
    TEST(x - y);
    TEST(-x);
    TEST((I)(long)a * (long)b);
    if (b) {
        TEST(a / b);
        TEST(a % b);
        if ((I)a != IMIN || (I)b != -1) {
            TEST((I)a / (I)b);
            TEST((I)a % (I)b);
        }
    }
}

static void update(U a, U b, unsigned n) {
    U pair[2] = {a, b};
    U *p = pair;
    TEST((*p++)++);
    TEST(pair[0]);
    TEST(--*p);
    TEST(*p += pair[0]);
    TEST(*p -= b);
    TEST(*p *= a);
    TEST(*p ^= b);
    TEST(*p &= a);
    TEST(*p |= b);
    TEST(*p <<= n);
    TEST(*p >>= (U)n);
    TEST(*p /= b | 1);
    TEST(*p %= a | 1);
    TEST(*p);

    I x = (I)a;
    TEST(x >>= (I)n);
    unsigned long lo = a;
    TEST(lo += b);
    TEST(lo *= a);
    TEST(lo /= b | 1);
    TEST(lo);
    struct { unsigned l:3; I x:64; unsigned r:3; } bits = {7, (long)a, 5};
    TEST(bits.x ^= b);
    TEST(bits.x);
    TEST(bits.l + bits.r);

    struct __attribute__((packed)) { unsigned char l; U x; unsigned char r; } v = {7, a, 11};
    TEST(v.x += b);
    TEST(v.x);
    TEST(v.l + v.r);
}

static void convert(U a) {
    TEST((I)(signed char)a);
    TEST((U)(short)a);
    TEST((I)(int)a);
    TEST((U)(long)a);
    TEST((I)(unsigned long)a);
    TEST((unsigned short)(I)a);
    TEST((unsigned int)a);
    TEST((unsigned long)(I)a);
    // This upper bound is exactly FLT_MAX. Larger inputs could overflow
    // float or round to 2^128 in the reverse conversion.
    if (a <= (UMAX << 104)) {
        TEST((U)(float)a);
        TEST((U)(double)a);
        TEST((U)(long double)a);
    }
    I x = (I)a >> 1;
    TEST((I)(float)x);
    TEST((I)(double)x);
    TEST((I)(long double)x);
    TEST((I)(double _Complex)x);
    TEST((I)(float _Complex)x);
    TEST((I)(long double _Complex)x);
}

static void fractions(void) {
    static volatile float f[] = {-0x1p127f, -0.75f, 1.5f, 0x1.fffffep126f};
    static volatile double d[] = {-0x1p127, -123.75, 0.5, 0x1.fffffffffffffp126};
    static volatile long double ld[] = {-0x1p127L, -1.5L, 0.75L, 0x1.fffffffffffffffep126L};
    for (unsigned i = 0; i < NELTS(f); i++) {
        TEST((I)f[i]);
        TEST((I)d[i]);
        TEST((I)ld[i]);
    }
}

static unsigned long next(void) {
    static unsigned long state = 197;
    state = state * 2862933555777941757UL + 3037000493UL;
    return state;
}

static U random_value(void) {
    U top = next();
    return (top << 64) | next();
}

#ifndef WIDE_CASES
#define WIDE_CASES 1024
#endif

int main(void) {
    fractions();
    for (unsigned i = 0; i < NELTS(edge); i++) {
        convert(edge[i]);
        for (unsigned j = 0; j < NELTS(edge); j++) {
            unsigned n = (i * NELTS(edge) + j) & 127;
            arithmetic(edge[i], edge[j], n);
            update(edge[i], edge[j], n);
        }
    }
    for (unsigned i = 0; i < WIDE_CASES; i++) {
        U a = random_value();
        U b = random_value();
        unsigned n = i & 127;
        convert(a);
        arithmetic(a, b, n);
        // Vary the divisor width independently of the dividend.
        arithmetic(a, b >> n, n);
        update(a, b, n);
    }
    for (unsigned i = 0; i < NELTS(observations); i++)
        if (observations[i].name)
            printf("%u %016lx %016lx %s\n", i, observations[i].hi,
                   observations[i].lo, observations[i].name);
    return 0;
}

_Static_assert(__LINE__ < NELTS(observations), "increase observation capacity");
