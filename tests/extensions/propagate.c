/* Unresolved references make a missed constant condition a link error.
   The unoptimized build executes the same checks at run time. */
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
#define INLINE static inline __attribute__((always_inline))
#ifdef __OPTIMIZE__
extern void impossible(void);
#else
static void impossible(void) { __builtin_trap(); }
#endif

static int values[] = {7, 10, 19};
static volatile int selector;
static volatile int touched;

INLINE unsigned int limited(unsigned long bits) {
    if (bits > 3ul)
        impossible();
    return bits;
}

static unsigned flags(int low, int high) {
    int x = low ? 1ul : 0;
    if (!high)
        return limited(x);
    x |= 2ul;
    return limited(x);
}

static int constants(int input) {
    const unsigned long a = (1ul << 41) | (1ul << 7) | 4;
    unsigned long b = (a & 255) | 1;
    unsigned char c = b;
    if (c != 133)
        impossible();

    void *p = (void *)(unsigned long)(values + 1);
    int *q = p;
#ifdef __OPTIMIZE__
    __asm__ volatile ("" : : "i"(&*q), "i"(c));
#endif
    int n = __builtin_object_size(q, 0);
    if (n >= 0 && n < (int)(sizeof(values) - sizeof(*q)))
        impossible();

    int result = input;
    if (input < 0)
        return result;
    result = 0;
    if (result == 0)
        goto finished;
    impossible();
finished:
    return *q + c;
}

static int control(int choice) {
    int n = 5;
    if (choice)
        goto after;
    n = 17;
after:
    for (int i = 0; i < 4; ++i) {
        if (n == 5) {
            n = 6;
            continue;
        }
        n = n + i;
    }
    switch (choice) {
    case 0: n = 2; break;
    case 1: break;
    default: n = 9; break;
    }
    return n;
}

static int narrow(int b) {
    signed char x = 1;
    if (b)
        x |= 128u;
    return x == -127;
}

INLINE int early_return(int n) {
    if (n & 1)
        return n + 1;
    return n;
}

static int across_branches(int n) {
    int zero = (++touched, 0);
    int result = early_return(n);
    if (zero)
        impossible();
    int flag = 0;
    if (n == 2)
        flag = 0;
    if (n == 3)
        flag = 0;
    if (flag)
        impossible();
    return result;
}

int main(void) {
    for (selector = 0; selector < 4; ++selector) {
        CHECK(flags(selector & 1, selector & 2) == (unsigned)selector);
        CHECK(control(selector) == (selector == 0 ? 2 : selector == 1 ? 12 : 9));
        CHECK(narrow(selector) == !!selector);
        CHECK(across_branches(selector) == selector + (selector & 1));
    }
    CHECK(touched == 4);
    CHECK(constants(selector) == 143 && constants(-1) == -1);
    int x = 1;
    int *p = &x;
    *p = 11;
    CHECK(x == 11);
    int count = 0;
    int k = 1;
    do {
        if (k & 4)
            break;
        k |= 4;
    } while (++count < 3);
    CHECK(k == 5 && count == 1);
    int local = 7;
    CHECK((local = 20, local + 1) == 21 && local == 20);
    CHECK(({ local = 16; local; }) == 16 && local == 16);
    return 0;
}
