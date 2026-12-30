#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int trace;

static int record(int n)
{
    trace = trace * 10 + n;
    return n;
}

int main(void)
{
    int a = 0, b = 0, c = 0;
    CHECK(!(a && record(9)));
    CHECK((!a || record(8)) == 1);
    CHECK(trace == 0);
    CHECK((record(1) && record(2) && !record(3)) == 0);
    CHECK(trace == 123);
    CHECK((record(4) || record(5)) == 1);
    CHECK(trace == 1234);
    CHECK((record(6) ? record(7) : record(8)) == 7);
    CHECK(trace == 123467);
    CHECK((record(0) ? record(1) : record(2)) == 2);
    CHECK(trace == 12346702);

    CHECK((a = b = c = 5) == 5);
    CHECK(a == 5 && b == 5 && c == 5);
    CHECK((a++, ++a, a * 2) == 14);
    CHECK((b = a++, (void)a, b) == 7);
    CHECK(a == 8);
    CHECK(sizeof(a++) == sizeof(int));
    CHECK(a == 8);
    CHECK(sizeof(record(9)) == sizeof(int));
    CHECK(trace == 12346702);
    return 0;
}
