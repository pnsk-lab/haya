#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

/* Prototype-scope [*] describes the same parameter as the definition's
   runtime bound. The first dimension is adjusted to a pointer. */
static int last(int n, int m, int a[*][*]);
static int last(int n, int m, int a[n][m])
{
    return a[n - 1][m - 1];
}

static int evaluations;
static int size_for(int n)
{
    ++evaluations;
    return n;
}

static int first(int n, const int a[restrict static size_for(n)])
{
    return a[0];
}

/* C11 still permits old-style definitions and their default promotions. */
static int total(value, scale, offset)
    int value;
    float scale;
    unsigned char offset;
{
    return (int)(scale * value) + offset;
}

int main(void)
{
    int data[2][3] = { { 4, 1, 0 }, { 5, 9, 6 } };
    int n = 3;
    typedef int Row[n++];
    const Row *view = (const Row *)data;
    CHECK(n == 4);
    CHECK(sizeof *view == 3 * sizeof(int) && view[1][0] == 5);
    CHECK(last(2, 3, data) == 6);
    CHECK(first(3, data[0]) == 4 && evaluations == 1);
    CHECK(total(36, 0.25f, 247) == 256);
    return 0;
}
