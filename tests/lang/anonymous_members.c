#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct Entry {
    int tag;
    union {
        struct { short x, y; };
        long amount;
        const char *name;
    };
    int tail;
};

static struct Entry pair = { .tag = 2, .x = 7, .y = -6, .tail = 99 };

int main(void)
{
    struct Entry *p = &pair;
    CHECK(p->tag == 2 && p->x == 7 && pair.y == -6);
    CHECK(p->tail == 99);
    p->x += 1;
    CHECK(pair.x == 8 && pair.y == -6);
    p->amount = 10000000000L;
    CHECK(pair.amount == 10000000000L);
    CHECK(pair.tag == 2 && pair.tail == 99);
    struct Entry named = { .name = "entry" };
    CHECK(named.tag == 0 && named.tail == 0 && named.name[2] == 't');
    return 0;
}
