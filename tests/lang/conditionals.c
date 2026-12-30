#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int flag;

static void set(int x)
{
    flag = x;
}

static int sign(int x)
{
    return x < 0 ? -1 : x > 0 ? 1 : 0;
}

int main(void)
{
    CHECK(sign(-3) == -1 && sign(7) == 1 && sign(0) == 0);
    int n = 2, m = 8;
    n ? set(3) : set(7);
    CHECK(flag == 3);
    !n ? (void)0 : set(9);
    CHECK(flag == 9);
    CHECK((n ? ++m, m * 2 : 0) == 18 && m == 9);
    CHECK((n ? n++ : ++m) == 2);
    CHECK(n == 3 && m == 9);
    CHECK((n ? -1L : 1U) == -1L);
    CHECK((n ? 0 : 1UL) - 1 == ~0UL);
    CHECK((n ? 42 : 0.25) == 42.0);

    const int *cp = &n;
    volatile int *vp = &m;
    const volatile int *both = n ? cp : vp;
    CHECK(*both == 3);
    CHECK(_Generic((n ? cp : vp), const volatile int *: 1, default: 0));
    CHECK(_Generic((n ? cp : 0), const int *: 1, default: 0));
    return 0;
}
