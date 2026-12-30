#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct Pair { int a, b; };

extern int table[];
static int *const middle = table + 2;
int table[] = { 3, 5, 7, 11 };
static int *const past = &table[4];
static struct Pair pairs[] = { { 1, 2 }, { 3, 4 } };
static int *const field = &pairs[1].b;
static const char *const suffix = "abcdef" + 3;
static int (*const whole)[4] = &table;

struct Link { struct Link *next; int value; };
static struct Link cycle = { &cycle, 9 };

static int add(int x) { return x + 5; }
static int (*const operation)(int) = add;

int main(void)
{
    CHECK(middle == &table[2] && *middle == 7);
    CHECK(past - middle == 2 && past[-1] == 11);
    CHECK(*field == 4 && field == &pairs[1].b);
    *field += 1;
    CHECK(pairs[1].b == 5);
    CHECK(suffix[0] == 'd' && suffix[3] == 0);
    CHECK((*whole)[3] == 11);
    CHECK(cycle.next == &cycle && cycle.next->next->value == 9);
    CHECK(operation(7) == 12);
    static int *local = &table[3] - 2;
    CHECK(*local == 5 && local + 1 == middle);
    return 0;
}
