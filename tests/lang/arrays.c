#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int sum_rows(int rows[][3], int n)
{
    int result = 0;
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < 3; ++j)
            result += rows[i][j];
    return result;
}

static int last_pair(const int p[static 3])
{
    return p[1] * 10 + p[2];
}

int main(void)
{
    int a[][3] = { { 1, 2, 3 }, { 4, 5, 6 }, { 7, 8, 9 } };
    int (*p)[3] = a;
    CHECK(sizeof a == 9 * sizeof(int));
    CHECK(sizeof a[0] == 3 * sizeof(int));
    CHECK(sizeof *p == 3 * sizeof(int));
    CHECK(2[a][1] == 8 && 1[2[a]] == 8);
    CHECK(*(*(p + 1) + 2) == 6 && p[2][0] == 7);
    CHECK(sum_rows(a, 3) == 45);
    CHECK(last_pair(a[2]) == 89);
    p += 2;
    CHECK(p - a == 2 && a - p == -2);
    CHECK(p[-1][0] == 4);
    (*--p)[2] = 42;
    CHECK(a[1][2] == 42);
    int (*whole)[3][3] = &a;
    CHECK((*whole)[1][2] == 42);
    CHECK((whole + 1) - whole == 1);
    return 0;
}
