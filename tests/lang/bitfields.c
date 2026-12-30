#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct Flags {
    unsigned low : 3;
    signed int delta : 5;
    unsigned : 2;
    unsigned high : 9;
    _Bool seen : 1;
    unsigned : 0;
    unsigned tail : 4;
};

static struct Flags global = { 7, -9, 511, 1, 15 };

static unsigned wrap(struct Flags *p, unsigned n)
{
    return p->low = n;
}

int main(void)
{
    struct Flags f = global;
    CHECK(f.low == 7 && f.delta == -9 && f.high == 511);
    CHECK(f.seen == 1 && f.tail == 15);
    CHECK(f.low++ == 7);
    CHECK(f.low == 0 && f.delta == -9);
    CHECK((f.delta += 3) == -6);
    CHECK(f.delta < 0 && f.delta * 2 == -12);
    CHECK(wrap(&f, 29) == 5 && f.low == 5);
    CHECK((f.high ^= 0x1aaU) == 0x55U);
    f.seen = 0;
    CHECK(!f.seen && f.high == 0x55U && f.delta == -6);
    CHECK(++f.tail == 0 && f.tail == 0);
    CHECK(global.low == 7 && global.delta == -9 && global.tail == 15);
    struct Flags partial = { .high = 341, .tail = 8 };
    CHECK(partial.low == 0 && partial.delta == 0 && !partial.seen);
    CHECK(partial.high == 341 && partial.tail == 8);
    return 0;
}
