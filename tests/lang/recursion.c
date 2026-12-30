#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int even(unsigned n);

static int odd(unsigned n)
{
    return n == 0 ? 0 : even(n - 1);
}

static int even(unsigned n)
{
    return n == 0 ? 1 : odd(n - 1);
}

static long fib(int n)
{
    if (n < 2) return n;
    return fib(n - 1) + fib(n - 2);
}

static long sum_frames(long n, const long *parent)
{
    long here = n;
    long previous = *parent;
    if (n == 0) return previous;
    long subtotal = sum_frames(n - 1, &here);
    return subtotal + here + previous;
}

int main(void)
{
    CHECK(even(0) && odd(1));
    CHECK(even(80) && !even(81));
    CHECK(fib(0) == 0 && fib(2) == 1 && fib(15) == 610);
    long first = 7;
    CHECK(sum_frames(4, &first) == 27);
    return 0;
}
