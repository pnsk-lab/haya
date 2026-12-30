#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int triangular(int n)
{
    int result = 0;
    while (n > 0)
        result += n--;
    return result;
}

int main(void)
{
    int n = 0, total = 0;
    CHECK(triangular(0) == 0 && triangular(100) == 5050);
    do {
        ++n;
        if (n == 2) continue;
        total += n;
    } while (n < 4);
    CHECK(n == 4 && total == 8);

    total = 0;
    for (int i = 0, j = 9; i < j; ++i, --j) {
        if (i == 1) continue;
        total += j;
        if (i == 3) break;
    }
    CHECK(total == 22);

    int i = 0;
    for (;;) {
        if (i == 5) break;
        ++i;
    }
    CHECK(i == 5);
    int count = 0;
    for (int outer = 0; outer < 5; ++outer) {
        for (int inner = 0; ; ++inner) {
            if (inner == outer) break;
            if (inner == 1) continue;
            ++count;
        }
    }
    CHECK(count == 7);
    do ++count; while (0);
    CHECK(count == 8);
    return 0;
}
