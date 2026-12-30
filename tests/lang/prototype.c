#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

/* At this call site the declaration intentionally supplies no prototype. */
static int promoted();

static int call_promoted(void)
{
    signed char n = -3;
    float scale = 2.5f;
    return promoted(n, scale);
}

static int promoted(int n, double scale)
{
    return n + (int)(scale * 10);
}

typedef int Unary(int);
static Unary square;

static int apply(int fn(int), int n)
{
    return fn(n);
}

static int square(int n)
{
    return n * n;
}

int main(void)
{
    CHECK(call_promoted() == 22);
    CHECK(apply(square, 7) == 49);
    int (*p)(int) = square;
    CHECK(apply(p, -4) == 16);
    return 0;
}
