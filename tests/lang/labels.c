#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int classify(int n, int flag)
{
    int result = 0;
    if (n < 0) goto negative;
    if (n > 0) {
        if (flag)
            result = 2;
        else
            result = 1;
    }
    goto done;
negative:
    result = -1;
done:
    return result;
}

int main(void)
{
    CHECK(classify(0, 1) == 0);
    CHECK(classify(-2, 0) == -1);
    CHECK(classify(3, 0) == 1 && classify(3, 1) == 2);

    int done = 0;
    int i = 0;
again:
    if (i++ < 2) goto again;
    for (;;) {
        for (int j = 0; j < 10; ++j) {
            done += j;
            if (j == 4) goto done;
        }
    }
done:
    CHECK(i == 3 && done == 10);
    return 0;
}
