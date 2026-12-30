#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

typedef struct Node Node;
struct Node {
    int value;
    Node *next;
};

struct Pair { int x, y; };
struct Block {
    struct Pair start;
    long payload[5];
    struct Pair end;
};

static struct Pair flip(struct Pair p)
{
    int tmp = p.x;
    p.x = p.y;
    p.y = tmp;
    return p;
}

static struct Block modify(struct Block b)
{
    b.start = flip(b.start);
    b.payload[4] += b.start.x;
    b.end.y = -1;
    return b;
}

int main(void)
{
    Node last = { 3, 0 }, middle = { 2, &last }, first = { 1, &middle };
    int total = 0;
    for (Node *p = &first; p; p = p->next) total += p->value;
    CHECK(total == 6 && first.next->next == &last);

    struct Block a = { { 3, 9 }, { 10, 20, 30, 40, 50 }, { 1, 2 } };
    struct Block b = modify(a);
    CHECK(a.start.x == 3 && a.payload[4] == 50 && a.end.y == 2);
    CHECK(b.start.x == 9 && b.start.y == 3 && b.end.y == -1);
    CHECK(b.payload[4] == 59 && b.payload[0] == 10);
    CHECK(modify(b).payload[4] == 62);
    struct Block c;
    CHECK((c = b).end.y == -1);
    c.payload[0] = 0;
    CHECK(b.payload[0] == 10);
    c.start = total ? a.start : b.start;
    CHECK(c.start.x == 3 && c.start.y == 9);
    return 0;
}
