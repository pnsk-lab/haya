#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

enum Token {
    NONE = -3,
    OPEN,
    CLOSE,
    FIRST = 1 << 4,
    SECOND = FIRST + 2,
    THIRD,
    END = THIRD + sizeof(int),
};

typedef enum Token Token;

static int classify(Token token)
{
    switch (token) {
    case OPEN: return 'L';
    case CLOSE: return 'R';
    case SECOND: return 'S';
    default: return '?';
    }
}

int main(void)
{
    CHECK(OPEN == -2 && CLOSE == -1);
    CHECK(FIRST == 16 && SECOND == 18 && THIRD == 19 && END == 23);
    CHECK(sizeof(SECOND) == sizeof(int));
    CHECK(classify(OPEN) == 'L' && classify(SECOND) == 'S');
    Token tok = (Token)CLOSE;
    CHECK(classify(tok) == 'R');
    enum { CAPACITY = 2 * (SECOND - FIRST), OTHER = CAPACITY + 1 };
    int values[CAPACITY] = { 1, 2, 3, 4 };
    CHECK(OTHER == 5 && values[CAPACITY - 1] == 4);
    {
        enum Token { SECOND = 7, EXTRA };
        enum Token inner = EXTRA;
        CHECK(inner == 8);
    }
    CHECK(SECOND == 18);
    return 0;
}
