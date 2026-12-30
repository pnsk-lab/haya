#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static void swap(int **a, int **b)
{
    int *tmp = *a;
    *a = *b;
    *b = tmp;
}

int main(void)
{
    int numbers[] = { 10, 20, 30, 40, 50 };
    int *first = numbers;
    int *end = numbers + 5;
    int *p = first, *q = end - 1;
    CHECK(p < q && end > p && q <= end);
    CHECK(&*p == first && &numbers[5] == end);
    swap(&p, &q);
    CHECK(*p == 50 && *q == 10);
    CHECK(p[-2] == 30);
    CHECK(*(2 + q) == 30);
    int total = 0;
    for (; q != end; ++q)
        total += *q;
    CHECK(total == 150 && q - first == 5);

    void *v = p;
    const int *pc = v;
    CHECK(*pc == 50 && v == p);
    int *null = 0;
    CHECK(!null && null == (void *)0);
    CHECK((total ? p : 0) == p);
    CHECK((null ? v : pc) == p);
    void *copy = 0;
    CHECK((copy = p) == v);

    unsigned int word = 0x11223344U;
    unsigned char *bytes = (unsigned char *)&word;
    CHECK(bytes[0] == 0x44 && bytes[3] == 0x11);
    bytes[1] = 0x55;
    CHECK(word == 0x11225544U);
    return 0;
}
