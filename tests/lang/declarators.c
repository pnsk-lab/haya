#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

typedef int Row[4];
typedef Row Grid[2];
typedef int *Slot;
typedef int Op(int, int);
typedef Op *Callback;
typedef int Row[4];

static Row rows[2] = { { 1, 2, 3, 4 }, { 5, 6, 7, 8 } };

static int (*choose_row(int i))[4]
{
    return &rows[i];
}

static int sum(Row r)
{
    return r[0] + r[1] + r[2] + r[3];
}

static int subtract(int a, int b) { return a - b; }
static int multiply(int a, int b) { return a * b; }

static int (*choose_op(int i))(int, int)
{
    return i ? multiply : subtract;
}

int main(void)
{
    Grid *g = &rows;
    CHECK(sizeof *g == 8 * sizeof(int));
    CHECK((*g)[1][3] == 8);
    CHECK(sum(*choose_row(0)) == 10 && sum(rows[1]) == 26);
    const Slot fixed = &rows[1][2];
    *fixed = 30;
    CHECK((*choose_row(1))[2] == 30);

    int (*callbacks[2])(int, int) = { subtract, &multiply };
    Callback (*table)[2] = &callbacks;
    CHECK(choose_op(1)(12, 4) == 48);
    CHECK((*choose_op(0))(12, 4) == 8);
    CHECK((*table)[1](6, 7) == 42);
    CHECK(sizeof(int (*[2])(int, int)) == 2 * sizeof(Callback));
    CHECK(sizeof(int (*)[4]) == sizeof(Row *));
    CHECK(sizeof(int [2][4]) == sizeof(Grid));
    return 0;
}
