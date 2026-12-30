typedef unsigned __int128 U;
typedef __int128 I;

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

static unsigned hits[6];

static U pair(unsigned long high, unsigned long low) {
    return ((U)high << 64) | low;
}

static U once(unsigned index, U value) {
    ++hits[index];
    return value;
}

static unsigned count(unsigned n) {
    ++hits[5];
    return n;
}

static int words(U value, unsigned long high, unsigned long low) {
    return (unsigned long)value == low && (unsigned long)(value >> 64) == high;
}

int main(void) {
    U a = pair(0x123456789abcdef0UL, 0xfedcba9876543210UL);
    U b = pair(0x64bfb1ab3dc1321bUL, 0xcdef123456789abcUL);
    U c = pair(0xd823bc981a13a447UL, 0x123456789abcdef0UL);
    U d = pair(0x017a226922798740UL, 0xf8edcba987654321UL);

    /* Each temporary must survive the calls on the opposite side. */
    U x = (once(0, a) + once(1, b)) * (once(2, c) - once(3, d));
    CHECK(words(x, 0xb4931f199cb82b96UL, 0xb65ef75a56ed1cf4UL));
    CHECK(words(x ^ ~b, 0x2fd3514d5e86e672UL, 0x844e1a91ff6a79b7UL));
    CHECK(words((a & b) | (c ^ d), 0xd97d9ef938ea3317UL, 0xeedd9fd15fd99fd1UL));
    CHECK(words(-c, 0x27dc4367e5ec5bb8UL, 0xedcba98765432110UL));

    U y = (c >> count(11)) ^ (a << once(4, 73));
    CHECK(words(y, 0xb96e349b3b676274UL, 0x88e2468acf13579bUL));
    for (int i = 0; i < 6; ++i)
        CHECK(hits[i] == 1);

    CHECK(words(c << 1, 0xb04779303427488eUL, 0x2468acf13579bde0UL));
    CHECK(words(c << 63, 0x891a2b3c4d5e6f78UL, 0));
    CHECK(words(c << 64, 0x123456789abcdef0UL, 0));
    CHECK(words(c << 65, 0x2468acf13579bde0UL, 0));
    CHECK(words(c >> 63, 1, 0xb04779303427488eUL));
    CHECK(words(c >> 64, 0, 0xd823bc981a13a447UL));
    CHECK(words(c >> 65, 0, 0x6c11de4c0d09d223UL));
    CHECK(words(c >> 127, 0, 1));
    CHECK(words((I)c >> 63, ~0UL, 0xb04779303427488eUL));
    CHECK(words((I)c >> 64, ~0UL, 0xd823bc981a13a447UL));
    CHECK(words((I)c >> 77, ~0UL, 0xfffec11de4c0d09dUL));

    CHECK(words(c * ((U)1 << 65), 0x2468acf13579bde0UL, 0));
    CHECK(words(c / ((U)1 << 63), 1, 0xb04779303427488eUL));
    CHECK(words(c / ((U)1 << 64), 0, 0xd823bc981a13a447UL));
    CHECK(words(c % ((U)1 << 65), 1, 0x123456789abcdef0UL));
    CHECK(words(c % ((U)1 << 127), 0x5823bc981a13a447UL, 0x123456789abcdef0UL));
    CHECK(words(c / (((U)1 << 64) + 1), 0, 0xd823bc981a13a446UL));
    CHECK(words((I)c / ((I)1 << 77), ~0UL, 0xfffec11de4c0d09eUL));
    return 0;
}
