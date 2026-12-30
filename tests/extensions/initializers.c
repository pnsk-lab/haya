#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

struct Pair { int x, y; };
struct Row { struct Pair columns[4]; int tag; };
struct Message { unsigned length; char text[]; };

static struct Message msg = { 4, "haya" };
static struct Row rows[] = {
    [1 ... 3].columns[2 ... 3].x = 9,
    [3].tag = 7,
};
static int calls;

static int next(void)
{
    return ++calls;
}

int main(void)
{
    CHECK(sizeof msg == sizeof(unsigned));
    CHECK(msg.text[2] == 'y' && msg.text[msg.length] == 0);
    CHECK(sizeof rows == 4 * sizeof(struct Row));
    CHECK(rows[0].columns[2].x == 0 && rows[1].columns[2].x == 9);
    CHECK(rows[2].columns[3].x == 9 && rows[3].columns[3].y == 0);
    CHECK(rows[3].tag == 7);

    /* The undesignated entry follows the final element of the range. */
    int sparse[] = { [2 ... 5] = next(), 11 };
    CHECK(calls == 1 && sizeof sparse == 7 * sizeof(int));
    CHECK(!sparse[0] && sparse[2] == 1 && sparse[5] == 1 && sparse[6] == 11);

    struct Row r[] = { [1 ... 3].columns[0 ... 2].y = next() };
    CHECK(calls == 2 && r[1].columns[0].y == 2 && r[3].columns[2].y == 2);
    CHECK(!r[0].columns[0].y && !r[1].columns[3].y);
    struct Pair points[] = { [2 ... 4] = { next(), -1 } };
    CHECK(calls == 3 && points[2].x == 3 && points[4].y == -1);

    struct Row replaced = { .columns[1] = points[2], .columns[1].x = 11 };
    CHECK(replaced.columns[1].x == 11 && replaced.columns[1].y == 0);

    unsigned dense[] = { [0 ... 511] = 0x12345678u };
    for (unsigned i = 0; i < 512; i++)
        CHECK(dense[i] == 0x12345678u);

    unsigned mixed[512] = { [4 ... 127] = 17, [201] = next(), [204 ... 511] = 33 };
    CHECK(calls == 4 && mixed[201] == 4);
    CHECK(!mixed[3] && mixed[4] == 17 && mixed[126] == 17 && !mixed[128]);
    CHECK(!mixed[203] && mixed[204] == 33 && mixed[510] == 33 && mixed[511] == 33);
    return 0;
}
