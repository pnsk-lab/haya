#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct Point { int x, y; };
static struct Point *origin = &(struct Point){ 0, 0 };
static int *flags = (int[]){ 4, 5, 6 };

static int length2(struct Point p)
{
    return p.x * p.x + p.y * p.y;
}

static int sum(const int a[], int count)
{
    int total = 0;
    for (int i = 0; i < count; ++i) total += a[i];
    return total;
}

int main(void)
{
#ifdef __OPTIMIZE__
    extern void unreachable_scalar(void);
    if ((int){ 0 } != 0 || 1 != (int){ 1 } || (int){ 0 })
        unreachable_scalar();
    if ((unsigned char){ (unsigned char)256 } ||
        (unsigned short){ (unsigned short)65537 } != 1)
        unreachable_scalar();
#endif
    int i = 0;
    CHECK((int){ ++i } == 1 && i == 1);
    CHECK((int){ ++i }++ == 2 && i == 2);
    CHECK(++(int){ 9 } == 10);
    int *cell = &(int){ 7 };
    *cell += 3;
    CHECK(*cell == 10);
    CHECK(origin->x == 0 && origin->y == 0);
    origin->x = 1;
    CHECK(length2(*origin) == 1);
    CHECK(flags[0] + flags[2] == 10);
    CHECK(sum((int[]){ 2, 3, 4 }, 3) == 9);
    CHECK(sizeof((int[]){ 1, 2, 3 }) == 3 * sizeof(int));
    int n = 3;
    struct Point *p = &(struct Point){ n, n + 1 };
    CHECK(length2(*p) == 25);
    p->x += 2;
    CHECK(p->x == 5 && p->y == 4);
    *p = (struct Point){ .y = 7 };
    CHECK(p->x == 0 && p->y == 7);
    CHECK(((struct Point){ 8, 9 }).y == 9);
    CHECK(((int[]){ 10, 20, 30 })[1] == 20);
    return 0;
}
