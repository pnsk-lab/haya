/* Check truncating signed division, 64-bit operations and wraparound. */
static long quotient(long a, long b)
{
    return (a / b) * 10 + (a % b);
}

static unsigned long rotate(unsigned long x, int n)
{
    return (x << n) | (x >> (64 - n));
}

int main(void)
{
    if (1 + 2 * 3 - 4 / 2 != 5) return __LINE__;
    if (2 * (3 + 4) != 14) return __LINE__;
    if (quotient(-29, 6) != -45) return __LINE__;
    if (quotient(29, -6) != -35) return __LINE__;
    if (quotient(-29, -6) != 35) return __LINE__;
    if (quotient(30000000007L, 10) != 30000000007L) return __LINE__;

    unsigned int high = 1U << 31;
    if ((high >> 30) != 2) return __LINE__;
    if (high + high != 0) return __LINE__;
    if (high * 3 != high) return __LINE__;
    if (high / 3 != 715827882U || high % 3 != 2) return __LINE__;

    unsigned long x = 0xabcdef0123456789UL;
    if (rotate(x, 16) != 0xef0123456789abcdUL) return __LINE__;
    if (rotate(rotate(x, 63), 1) != x) return __LINE__;
    if ((x ^ ~x) != 0xffffffffffffffffUL) return __LINE__;
    if ((x & 0xff00000000000000UL) != 0xab00000000000000UL)
        return __LINE__;
    if ((x / 91) * 91 + x % 91 != x) return __LINE__;
    if (0x100000001UL * 0x100000001UL != 0x200000001UL)
        return __LINE__;
    return 0;
}
