/* These stubs test calls that the ordinary scalar inliner cannot duplicate.
   Link-time sentinels make the optimized build check branch elimination. */
#ifdef __OPTIMIZE__
extern void unavailable(void);
extern int absent[];
#else
static void unavailable(void) {}
static int absent[1];
#endif

typedef struct { unsigned long value; } Slot;
typedef struct { Slot first, second; } Pair;

static int count;

static inline int unwrap(Pair *p);
static inline int feature(const Slot *p);
static inline int unwrap(Pair *p) { return feature(&p->second); }
static inline int feature(const Slot *p) { return 0 && p->value; }
static inline int disabled(Slot s) { return 0; }
static inline int guarded(int x)
{
    if (0) return 1;
    if (sizeof(int) == 4) { return 0; }
    count += x;
    return 1;
}
static inline void sink(const int *p, int n) {}
static inline void wrapper(const int *p) { sink(p, 3); }
static inline int six(int a, int b, int c, int d, int e, int f) { return -3; }
static inline void active(int x) { if (1) { ; } count += x; }
static inline int maybe(int x) { if (x) return 7; return 8; }

static inline __attribute__((always_inline)) int known(int x)
{
    return __builtin_constant_p(x) ? x + 10 : x;
}

static int bump(void) { return ++count; }
static int *get_address(void) { ++count; return &count; }
static int (*volatile indirect)(Slot) = disabled;

int main(void)
{
    Pair p = {{9}, {11}};
    Slot *q = &p.first;
    if (unwrap(&p) || disabled(*q) || disabled(p.second) || guarded(99))
        unavailable();
    wrapper(absent);
    if (count || indirect(*q)) return 1;
    sink(get_address(), 3);
    if (count != 1) return 2;
    int x = 0, y = 0;
    if (six(++x, bump(), 1, 2, 3, ++y) != -3) return 3;
    if (x != 1 || y != 1 || count != 2) return 4;
    if (six(0, 0, 0, 0, 0, bump()) != -3 || count != 3) return 5;
    if (guarded(bump()) || count != 4) return 6;
    if (unwrap((++x, &p)) || x != 2) return 7;
    active(5);
    if (count != 9 || maybe(0) != 8 || maybe(1) != 7) return 8;
#ifdef __OPTIMIZE__
    if (known(4) != 14) return 9;
#endif
    return 0;
}
