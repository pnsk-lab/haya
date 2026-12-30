#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct Point { int x, y; };
struct Shape { int id; struct Point points[4]; int color; };

static int slots[] = { [5] = 10, 11, [1] = 3, 4 };
static struct Shape shape = {
    .points[2].x = 7, 8,
    .color = 6,
    .points[0].y = -1,
    .id = 9
};

int main(void)
{
    CHECK(sizeof slots / sizeof *slots == 7);
    CHECK(slots[0] == 0 && slots[1] == 3 && slots[2] == 4);
    CHECK(slots[4] == 0 && slots[5] == 10 && slots[6] == 11);
    CHECK(shape.id == 9 && shape.color == 6);
    CHECK(shape.points[0].x == 0 && shape.points[0].y == -1);
    CHECK(shape.points[2].x == 7 && shape.points[2].y == 8);
    CHECK(shape.points[3].x == 0 && shape.points[3].y == 0);

    enum { SIZE = 4 };
    int index = 3;
    int sparse[SIZE] = { [SIZE - 1] = index, [1] = index + 1 };
    CHECK(sparse[0] == 0 && sparse[1] == 4 && sparse[3] == 3);
    struct Shape local = { .points = { [1] = { .y = index } }, .id = 4 };
    CHECK(local.id == 4 && local.color == 0);
    CHECK(local.points[1].y == 3 && local.points[1].x == 0);
    return 0;
}
