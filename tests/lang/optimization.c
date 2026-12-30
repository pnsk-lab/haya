#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

/* Cover both ordinary and compound operations at different widths. */
static unsigned long split_high(unsigned long x)
{
    unsigned long low = x % (1UL << 63);
    x /= 1UL << 63;
    return (x << 63) | low;
}

static unsigned split_byte(unsigned char x)
{
    unsigned char y = x;
    x /= 128u;
    y %= 128u;
    return x * 128u + y;
}

static int aliases(int p)
{
    int a = 1, x = 5;
    int *q = &a;
    for (int i = 0; i < 200; ++i) {
        ++a;
        ++p;
        ++*q;
        ++*(&x);
        ++*(&*q);
    }
    return p + a + x;
}

/* Constant tests do not exclude branches entered through labels. */
static int labels(int x)
{
    int sum = 0;
    if (x == 1) goto inside;
    if (0) {
    inside:
        ++sum;
    } else {
        sum += 2;
    }
    switch (x) {
    case 1:
        sum += 3;
        break;
    default:
        if (0) {
        case 2:
            sum += 5;
        } else {
            sum += 7;
        }
    }
    return sum;
}

static volatile int calls;

static int bump(void)
{
    ++calls;
    return 42;
}

static int digits(int a, int b, int c)
{
    return 100 * a + 10 * b + c;
}

struct pair { unsigned a, b; };

static unsigned sum(struct pair p)
{
    return p.a + p.b;
}

static unsigned fields(void)
{
    /* Only the first record is used exclusively through scalar fields. */
    struct pair local = { 3, 5 };
    struct pair aliased = { 1, 2 };
    struct pair copied = { 7, 9 };
    unsigned *ref = &aliased.b;
    for (unsigned i = 0; i < 10; i++) {
        local.a += local.b++;
        ++*ref;
        copied.a += 2;
    }
    return local.a + local.b + aliased.a + aliased.b + sum(copied);
}

int main(void)
{
    CHECK(aliases(10) == 1016);
    CHECK(fields() == 98 + 15 + 1 + 12 + 36);
    CHECK(labels(1) == 4);
    CHECK(labels(2) == 7);
    CHECK(labels(3) == 9);

    for (unsigned x = 0; x < 256; ++x) {
        CHECK(split_byte((unsigned char)x) == x);
        CHECK(split_high(x) == x);
        CHECK(split_high(~(unsigned long)x) == ~(unsigned long)x);
        CHECK((x / 8u) * 8u + x % 8u == x);
    }

    int n = 0;
    for (++n; 0; ++n) n += 100;
    while (0) n *= 100;
    CHECK(n == 1);
    CHECK(digits(n + 0, 1 ? n * 2 : 0, (n & 0) + 3) == 123);
    int previous = (n++, n++);
    CHECK(previous == 2 && n == 3);

    CHECK(bump() * 0 == 0);
    CHECK((bump() & 0) == 0);
    CHECK(bump() % 1 == 0);
    CHECK(0 * bump() == 0);
    CHECK((bump() && 0) == 0);
    CHECK((bump() || 1) == 1);
    CHECK((0 || bump()) == 1);
    CHECK((1 && bump()) == 1);
    CHECK((0 && bump()) == 0);
    CHECK((1 || bump()) == 1);
    CHECK(calls == 8);
    return 0;
}
