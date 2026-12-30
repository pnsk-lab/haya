/* An assignment in a runtime fallback must not hide an earlier constant
   result. The optimized build also checks for stray link-time references. */
#define INLINE static inline __attribute__((always_inline))
#ifdef __OPTIMIZE__
extern void invalid_size(void);
#else
static void invalid_size(void) { __builtin_trap(); }
#endif

static volatile unsigned hits;
static volatile unsigned long input = 17;

INLINE unsigned bits(unsigned long n) {
    if (__builtin_constant_p(n)) {
        if (n <= 1) return 0;
        return __builtin_constant_p(n - 1) ? 64 - __builtin_clzll(n - 1) : 99;
    }
    --n;
    return n ? 64 - __builtin_clzll(n) : 0;
}

INLINE int shifted(unsigned char n, int by) {
    if (__builtin_constant_p(n)) {
        if (by) return (int)n << by;
        return n;
    }
    n += 1;
    return n;
}

INLINE unsigned effect(unsigned n) {
    if (__builtin_constant_p(n)) {
        ++hits;
        return n;
    }
    return n;
}

int main(void) {
    if (bits(1) || bits(8 * 4096UL) != 15 || bits(32769) != 16 ||
        bits(1UL << 63) != 63 || bits(~0UL) != 64 || shifted((unsigned char)258, 3) != 16)
        invalid_size();
    if (bits(33) > 5)
        ++hits;
    if (hits != 1 || bits(input++) != 5 || input != 18)
        return 1;
    if (effect(9) != 9 || hits != 2)
        return 2;
    return 0;
}
