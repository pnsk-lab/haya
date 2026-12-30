#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

typedef long (*Reducer)(long, int);

struct Rule {
    Reducer fn;
    long initial;
};

static long sum(long a, int b) { return a + b; }
static long product(long a, int b) { return a * b; }

static long reduce(const int *a, int count, long value, long fn(long, int))
{
    for (int i = 0; i < count; ++i)
        value = (*fn)(value, a[i]);
    return value;
}

static const struct Rule rules[] = { { sum, 0 }, { product, 1 } };

int main(void)
{
    int data[] = { 1, 2, 3, 4, 5 };
    Reducer fp = &product;
    CHECK(fp == product && *fp == &product);
    CHECK(fp(6, 7) == 42);
    CHECK((fp == sum ? product : sum)(6, 7) == 13);
    CHECK(reduce(data, 5, rules[0].initial, rules[0].fn) == 15);
    CHECK(reduce(data, 5, rules[1].initial, rules[1].fn) == 120);
    const struct Rule *rule = &rules[1];
    CHECK(rule->fn(5, 6) == 30);
    fp = 0;
    CHECK(!fp && (fp ? fp : sum)(3, 4) == 7);
    return 0;
}
