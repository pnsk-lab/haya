#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

int count = 7;
typedef unsigned long Width;
struct value { int i; };

static int change(int count)
{
    int start = count;
    {
        extern int count;
        count += start;
    }
    return count;
}

int main(void)
{
    CHECK(change(4) == 4 && count == 11);
    Width n = 99;
    {
        int Width = 12;
        CHECK(Width == 12 && sizeof(Width) == sizeof(int));
        int count = 5;
        for (int count = 0; count < 3; ++count)
            n += count;
        CHECK(count == 5);
    }
    CHECK(sizeof(Width) == 8 && n == 102 && count == 11);

    struct value value = { 3 };
    {
        struct value { long i; long j; };
        struct value inner = { 4, 5 };
        CHECK(sizeof inner == 16);
        CHECK(inner.j + value.i == 8);
    }
    CHECK(sizeof(struct value) == sizeof(int));
    {
        enum { count = 42 };
        CHECK(count == 42);
    }
    CHECK(count == 11);
    return 0;
}
