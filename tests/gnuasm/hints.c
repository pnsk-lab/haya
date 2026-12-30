static inline int in_range(unsigned long address, unsigned long size)
{
    if (__builtin_constant_p(size <= 8) && size <= 8) {
        unsigned long limit;
        asm inline ("mov %1,%0" : "=r"(limit) : "i"(9UL));
        return address <= limit;
    }
    return address + size >= address;
}

static inline __attribute__((always_inline)) long extend(unsigned long bits, int shift)
{
    return (long)(bits << shift) >> shift;
}

static inline unsigned long narrow(unsigned long address)
{
    return extend(address, 16);
}

int main(void)
{
    unsigned long v = 8;
    asm volatile ("" : "+r"(v));
    if (!in_range(++v, 4) || in_range(++v, 4))
        return 1;
    if (narrow(++v) != 11 || v != 11)
        return 2;
    return narrow(0xffffffffffffUL) != ~0UL;
}
