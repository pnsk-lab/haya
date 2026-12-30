#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct sample { int tag, value; };

static inline _Bool single_bit(unsigned long x) { return x && !(x & (x - 1)); }
static inline int square(int x) { return x * x; }
static inline unsigned low_word(void *p) { return (unsigned)(unsigned long)p; }
static inline int low_byte(int x) { return (signed char)x; }
static inline int select_value(int take, int value) { return take ? value : -4; }
static int digits(int a, int b, int c) { return a * 100 + b * 10 + c; }
static unsigned char narrow(unsigned char a, int b) { return a + b; }
static _Bool positive(int n) { return n > 0; }
static float half(float x) { return x * 0.5f; }
static float as_float(double x) { return x; }

static inline _Bool in_range(const struct sample *p)
{
    return p->tag >= 10 && p->tag <= 20;
}

static int value_or(const struct sample *p, int fallback)
{
    return p ? p->value : fallback;
}

static int visits;
static int tick(void) { return ++visits; }
static int local_copy(int x) { return ++*(&x); }
static int sum_down(int n) { return n ? n + sum_down(n - 1) : 0; }

int main(void)
{
#ifdef __OPTIMIZE__
    extern void missing_fold(void);
    if (!single_bit((1UL << 12) / 2) || single_bit((3UL << 11) - 1))
        missing_fold();
    if (digits(1 << 1, 7 % 5, 3 - 1) != 222)
        missing_fold();
#endif
    int side = 1;
    CHECK(single_bit(1UL << ++side) && side == 2);
    CHECK(!single_bit((unsigned long)side++ + 1) && side == 3);
    int x = 2, y = 3;
    CHECK(square(x) == 4 && square(y) == 9);
    CHECK(digits(square(x), select_value(1, y), positive(y)) == 431);
    CHECK(digits(select_value(1, x), select_value(0, y), square(x)) == 164);

    unsigned a = 511;
    CHECK(narrow(a, 5) == 4);
    CHECK(narrow(a, -10) == 245);
    float f = 9.5f;
    double d = 16777216.25;
    CHECK(half(f) == 4.75f);
    CHECK((double)as_float(d) == 16777216.0);

    struct sample s = { 14, 72 };
    const struct sample *p = &s;
    CHECK(in_range(p));
    s.tag = 21;
    CHECK(!in_range(&s));
    CHECK(value_or(p, 6) == 72);
    p = 0;
    CHECK(value_or(p, 6) == 6);

    /* A call evaluates its arguments once, before entering the callee. */
    CHECK(square(tick()) == 1 && visits == 1);
    CHECK(select_value(0, tick()) == -4 && visits == 2);
    CHECK(low_byte(tick() ? 511 : 0) == -1 && visits == 3);
    struct slot { void *address; } list[] = { { &s } };
    int next = 0;
    CHECK(low_word(list[next++].address) == (unsigned)(unsigned long)&s && next == 1);
    CHECK(square(x++) == 4 && x == 3);
    CHECK(local_copy(x) == 4 && x == 3);
    CHECK(sum_down(10) == 55);
    int (*indirect)(int) = square;
    CHECK(indirect(5) == 25);
    return 0;
}
