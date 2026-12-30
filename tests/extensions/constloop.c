/* Only a proven result may remove a link-time check. */
#ifdef __OPTIMIZE__
extern void bad_constant(void);
#else
static void bad_constant(void) {}
#endif
#define INLINE static inline __attribute__((always_inline))
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const unsigned char weights[] = { [0] = 250, [4] = 20, [2] = 3 };
static const signed short offsets[] = { -5, -32768, 32767, 7 };
static const unsigned long long high[] = { 1ULL << 63, 0xffffffffffffffffULL };
static const unsigned zeros[4] = {0};

INLINE unsigned char total(void) {
    unsigned char v = 1;
    int i;
    for (i = 0; i < COUNT(weights); i++)
        v += weights[i];
    return v;
}

INLINE int backwards(void) {
    int result = -2;
    for (int i = COUNT(offsets) - 1; i >= 0; --i) {
        result += offsets[i];
    }
    return result;
}

INLINE unsigned long long mixed(void) {
    unsigned long long t = 0;
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 2; ++j) {
            t += high[j] > (1ULL << 62) ? weights[j] : zeros[i];
        }
    return t;
}

/* Neither external input nor state that changes between calls is constant. */
static unsigned mutable[] = {2, 4};
static volatile unsigned count;
static const unsigned long addresses[] = {(unsigned long)&mutable[0]};

INLINE unsigned reads(void) {
    unsigned val = 0;
    for (int i = 0; i < 2; i++) {
        count++;
        val += mutable[i];
    }
    return val;
}

INLINE unsigned long address(void) {
    unsigned long val = 0;
    for (int i = 0; i < COUNT(addresses); i++)
        val |= addresses[i];
    return val;
}

INLINE int state(void) {
    static int x = 1;
    for (int i = 0; i != 3; i++)
        x += i;
    return x;
}

int main(void) {
    if (total() != 18 || backwards() != -1 || mixed() != 500)
        bad_constant();
    if (reads() != 6 || count != 2)
        return 1;
    mutable[1] = 5;
    if (reads() != 7 || count != 4)
        return 2;
    if (address() != (unsigned long)&mutable[0])
        return 3;
    if (state() != 4 || state() != 7)
        return 4;
    return 0;
}
