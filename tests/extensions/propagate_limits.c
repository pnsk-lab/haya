/* A retained call in an optimized build is a link error. */
#ifdef __OPTIMIZE__
extern void impossible(void);
#else
static void impossible(void) { __builtin_trap(); }
#endif
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static volatile unsigned effects;
static const unsigned long long limit = (-4ull << 39);
static const signed char delta = -17;
static int object;
static const unsigned long address = (unsigned long)&object;

static int bounded(int choice) {
    unsigned long long start = (++effects, choice) ?
        0xff11000000000000ull : 0xffff888000000000ull;
    if (start >= limit || limit != (-4ull << 39) || limit > 0xffffffff80000000ull)
        impossible();
    if (58 < ((++effects, choice) ? 52 : 46) - 12 || delta != -17)
        impossible();
    return start == 0xff11000000000000ull;
}

static unsigned overwritten(unsigned n) {
    n = 0;
    if (n > 0)
        impossible();
    return n;
}

static unsigned skipped(unsigned n, int skip) {
    if (skip)
        goto use;
    n = 0;
use:
    return n >= 12 ? n : 0;
}

static unsigned flags(int choice) {
    unsigned bits = 1u;
    if (choice)
        bits |= ((1u << 3) + 0u) | ((1u << 11) - 0u) | (0u + (1u << 5));
    if (bits & 0xffff0000u)
        impossible();
    return bits;
}

static int edge(int choice) {
    unsigned n = (choice ? 3u : 7u) - 4u;
    return n >= 3u && ((choice ? 1u : 3u) + 2u) >= 5u;
}

int main(void) {
    CHECK(bounded(0) == 0 && bounded(1) == 1 && effects == 4);
    CHECK(overwritten(7) == 0 && skipped(12, 0) == 0 && skipped(12, 1) == 12);
    CHECK(flags(0) == 1u && flags(1) == 2089u);
    CHECK(edge(0) && !edge(1));
    CHECK((int *)address == &object);
    return 0;
}
