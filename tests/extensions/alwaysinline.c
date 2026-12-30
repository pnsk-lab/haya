#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
#define INLINE static inline __attribute__((__always_inline__))

static int calls;
static int table[] = {11, 22, 33};

static __attribute__((noinline)) int bump(int n)
{
    ++calls;
    return n + 1;
}

INLINE int twice(int x, int unused)
{
    return x + x;
}

INLINE int mutate(int x)
{
    int *p = &x;
    ++*p;
    x += 5;
    return x;
}

INLINE void accumulate(int *p, int n)
{
    if (n < 0)
        return;
    *p += mutate(n);
}

/* Every expansion, including the out-of-line definition for the function
   pointer, needs independent jump targets and cloned dispatch entries. */
INLINE int select_value(int n)
{
    int total = 0;
    switch (n) {
    case 1: case 2:
        total = 8;
        goto done;
    case 3 ... 5:
        return 20;
    case 6:
        total = 4;
        break;
    case 7:
        return 90;
    default:
        total = 3;
    }
    for (int i = 0; i < n; i++) {
        if (i == 2) continue;
        if (i == 5) return total;
        total += i;
    }
done:
    return total + 1;
}

static int (*volatile indirect)(int) = select_value;

INLINE int dynamic(int n)
{
    if (!n) return 0;
    int a[n + 1];
    a[n] = 4;
    return ({ if (n == 3) return a[n] + 1; a[n]; });
}

struct Pair { int x, y; };

register unsigned long stack_top __asm__("rsp");

/* Splitting the record into two locals must preserve fixed registers. */
static __attribute__((noinline)) int check_stack(int x)
{
    struct Pair pair;
    pair.x = x;
    pair.y = bump(pair.x);
    return pair.y == pair.x + 1 && (unsigned long)&x - stack_top < 4096;
}

INLINE struct Pair change(struct Pair p)
{
    p.x += p.y;
    return p;
}

INLINE int specialized(int n)
{
    return __builtin_constant_p(n) ? n + 1 : n - 1;
}

INLINE unsigned long extent(char *p)
{
    return __builtin_object_size(p, 0);
}

/* These constraints require both arguments to survive as constants. */
INLINE int immediate(int k, int *p)
{
    __asm__ volatile ("" : : "i"(k), "i"(p), "i"(bump));
    return *p + k;
}

INLINE int nested(int n)
{
    return immediate(n + 2, table + 1);
}

/* In optimized builds, an unreachable arm must not leave a relocation. */
#ifdef __OPTIMIZE__
extern int missing(void);
#else
static int missing(void) { return -1; }
#endif

INLINE unsigned select_width(int ignored)
{
    return 0xfffffffeu;
}

INLINE unsigned long checked_offset(unsigned x)
{
    do {
        if (x > 15)
            missing();
    } while (0);
    return 0x10000UL - (x << 12);
}

struct Owner { struct Pair *record; };

static inline _Bool disabled(struct Owner *p)
{
    return p->record && (p->record->x & 0);
}

static int guarded(struct Owner *p)
{
    _Bool active = disabled(p);
    if (!active)
        (void)select_value(p->record != 0);
    if (active || (disabled(p) && missing()))
        return missing();
    return 0;
}

static int branches(int x)
{
    if ((checked_offset(7) + 0x7000) & 0xffff)
        return missing();
    if ((bump(x), 0) && missing())
        return -1;
    if (!((bump(x), 2) || missing()))
        return -2;
    while ((bump(x), 0))
        missing();
    for (int i = bump(x); bump(i) && 0; missing())
        missing();
    if (bump(x) && bump(x) && 0)
        return missing();
    if (!(bump(x) & 0))
        ++x;
    else
        return missing();
    switch (select_width(bump(x))) {
    case 1:
        return missing();
    case 0xfffffffdU ... 0xffffffffU:
        x += 2;
        break;
    default:
        return missing();
    }
    return x;
    missing();
}

static int other_entry(int x)
{
    if (x) goto other;
    switch (2) {
    case 2: return 4;
    case 3:
    other: return 9;
    }
    return 0;
}

#ifdef __SIZEOF_INT128__
INLINE unsigned __int128 wide(unsigned __int128 x)
{
    return x + 1;
}
#endif

int main(void)
{
    int n = 5;
    CHECK(twice(bump(2), bump(7)) == 6 && calls == 2);
    CHECK(mutate(4) == 10 && mutate(mutate(4)) == 16);
    accumulate(&n, -1);
    accumulate(&n, 2);
    CHECK(n == 13);
    CHECK(select_value(1) == 9 && select_value(5) == 20);
    CHECK(select_value(6) == 12 && indirect(6) == 12);
    CHECK(select_value(7) == 90 && select_value(0) == 4);
    CHECK(dynamic(0) == 0 && dynamic(3) == 5 && dynamic(5) == 4);
    struct Pair p = {4, 7};
    struct Pair q = change(change(p));
    CHECK(p.x == 4 && q.x == 18 && q.y == 7);
    struct Owner o = { &q };
    CHECK(guarded(&o) == 0);
    o.record = 0;
    CHECK(guarded(&o) == 0);
    volatile int x = 6;
    CHECK(specialized(3 + 4) == 8 && specialized(x) == 5);
    char buf[23];
    CHECK(extent(buf) == 23 && extent(&buf[3]) == 20);
    CHECK(immediate(7, table + 2) == 40 && nested(5) == 29);
    CHECK(branches(3) == 6 && calls == 11);
    CHECK(other_entry(0) == 4 && other_entry(1) == 9);
    CHECK(check_stack(3) && calls == 12);
#ifdef __SIZEOF_INT128__
    CHECK(wide((unsigned __int128)1 << 96) == ((unsigned __int128)1 << 96) + 1);
#endif
    return 0;
}
