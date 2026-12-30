#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

enum {
    SELECTED = 1 ? 42 : 1 / 0,
    LEFT = 0 && (1 / 0),
    RIGHT = 1 || (1 / 0),
    MASK = (unsigned char)-1,
    WIDTH = (int)3.75,
    LENGTH = WIDTH + RIGHT
};

static unsigned long wrapped = 0xffffffffffffffffUL + 2;
static long negative = (long)(-3.5 * 4.0);
static double fraction = (double)(2 + 5) / 4;
static unsigned int folded = (0xabcdef01U << 4) ^ (0x12345678U >> 8);
static int values[LENGTH] = { SELECTED, LEFT, RIGHT, MASK };

int main(void)
{
    CHECK(values[0] == 42 && values[1] == 0);
    CHECK(values[2] == 1 && values[3] == 255);
    CHECK(sizeof values == 4 * sizeof(int));
    CHECK(wrapped == 1 && negative == -14);
    CHECK(fraction == 1.75);
    CHECK(folded == 0xbcccc446U);
    return 0;
}
