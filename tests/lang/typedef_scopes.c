#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

typedef int Index;
typedef struct Cell Cell;
typedef const Cell Readonly;
struct Cell {
    Index Index;
    Readonly *next;
};

static Index get(Readonly *p)
{
    return p->Index;
}

static int shadow(Index Index)
{
    return Index + 1;
}

int main(void)
{
    Cell last = { 4, 0 }, first = { 3, &last };
    CHECK(get(&first) == 3 && get(first.next) == 4);
    CHECK(shadow(5) == 6);
    {
        Index Index = 12;
        CHECK(Index == 12);
        Index *= 2;
        CHECK(Index == 24);
    }
    {
        typedef long Index;
        Index n = 5000000000L;
        CHECK(sizeof(Index) == 8 && n == 5000000000L);
    }
    CHECK(sizeof(Index) == 4 && sizeof(Readonly) == sizeof(Cell));
    return 0;
}
