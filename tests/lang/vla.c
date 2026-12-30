#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int total(int n, int m, int matrix[n][m])
{
    int sum = 0;
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < m; ++j)
            sum += matrix[i][j];
    return sum;
}

static int exercise(int n, int m)
{
    int matrix[n][m];
    int (*row)[m] = matrix;
    CHECK(sizeof matrix == (unsigned)n * m * sizeof(int));
    CHECK(sizeof *row == (unsigned)m * sizeof(int));
    CHECK(&matrix[n - 1] - row == n - 1);
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < m; ++j)
            row[i][j] = i * m + j + 1;
    int length = n * m;
    CHECK(total(n, m, matrix) == length * (length + 1) / 2);
    ++m;
    CHECK(sizeof matrix == (unsigned)length * sizeof(int));
    CHECK(row[1][0] == m);
    return 0;
}

int main(void)
{
    int line = exercise(2, 5);
    if (line) return line;
    line = exercise(7, 3);
    if (line) return line;
    int n = 3;
    int a[n++];
    CHECK(n == 4 && sizeof a == 3 * sizeof(int));
    CHECK(sizeof(int[n++]) == 4 * sizeof(int));
    CHECK(n == 5);
    int sum = 0;
    for (int i = 1; i <= 64; ++i) {
        int values[i];
        values[i - 1] = i;
        if ((i & 1) == 0) continue;
        sum += values[i - 1];
    }
    CHECK(sum == 1024);
    return 0;
}
