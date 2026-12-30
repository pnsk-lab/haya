#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct Row { char label[5]; int data[4]; };

static struct Row rows[3] = {
    { "one", { 11, 12 } },
    { "two", { 21 } },
};

static int once(void)
{
    static int called;
    return ++called;
}

int main(void)
{
    CHECK(rows[0].label[3] == 0 && rows[0].data[2] == 0);
    CHECK(rows[1].label[2] == 'o' && rows[1].data[0] == 21);
    CHECK(rows[2].label[1] == 0 && rows[2].data[3] == 0);
    int n = 4, m = n + 1;
    struct Row local[] = {
        { "a", { n + m, once() } },
        rows[0],
        { "b", { n * m } },
    };
    CHECK(sizeof local == 3 * sizeof(struct Row));
    CHECK(local[0].data[0] == 9 && local[0].data[1] == 1);
    CHECK(local[0].data[2] == 0 && local[0].label[4] == 0);
    CHECK(local[1].data[1] == 12 && local[1].label[0] == 'o');
    CHECK(local[2].data[0] == 20 && local[2].data[3] == 0);
    CHECK(once() == 2);

    int values[][3] = { { 1 }, { 2, 3 }, { 4, 5, 6 } };
    CHECK(values[0][1] == 0 && values[1][2] == 0 && values[2][2] == 6);
    int scalar = { 42 };
    CHECK(scalar == 42);
    return 0;
}
