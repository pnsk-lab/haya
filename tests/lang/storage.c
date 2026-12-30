#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

int number;
extern int number;
int number = 15;
int number;
static long table[4];
extern long table[4];

static int *counter(void)
{
    static int state = 3;
    static int *slot = &state;
    ++*slot;
    return slot;
}

static inline void copy_three(int *restrict out, const int *restrict in)
{
    for (register int i = 0; i < 3; ++i)
        out[i] = in[i];
}

int main(void)
{
    CHECK(number == 15);
    CHECK(table[0] == 0 && table[3] == 0);
    int *p = counter();
    CHECK(*p == 4);
    CHECK(p == counter());
    CHECK(*p == 5);
    {
        static int state;
        ++state;
        CHECK(state == 1);
    }
    CHECK(*counter() == 6);
    volatile int gate = 2;
    gate += 7;
    CHECK(gate == 9);
    int data[3] = { 1, -4, 8 };
    int result[3];
    copy_three(result, data);
    CHECK(result[0] == 1 && result[1] == -4 && result[2] == 8);
    return 0;
}
