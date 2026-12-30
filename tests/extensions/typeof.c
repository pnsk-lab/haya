#include <stddef.h>
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

struct __attribute__((__packed__, aligned(2))) Pair {
    char tag;
    unsigned value;
};
enum Code { LOW = -128, HIGH = 127 } __attribute__((packed));
enum __attribute__((packed)) Wide { MAX = 65535 };

_Static_assert(sizeof(struct Pair) == 6 && _Alignof(struct Pair) == 2, "layout");
_Static_assert(offsetof(struct Pair, value) == 1, "packed field");
_Static_assert(sizeof(enum Code) == 1 && sizeof(enum Wide) == 2, "enum range");

int main(void)
{
    int n = 4;
    int data[3][n];
    int (*p)[n] = data;
    __typeof__(*p++) a, b;
    CHECK(p == data + 2);
    CHECK(sizeof a == 4 * sizeof(int) && sizeof b == sizeof a);
    __typeof__(n++) fixed = 9;
    CHECK(n == 4 && fixed == 9);
    struct Pair pair = { 'a', 0xdeadbeefu };
    CHECK(pair.value == 0xdeadbeefu);
    enum Code code = LOW;
    enum Wide wide = MAX;
    CHECK(code < 0 && wide == 65535);
    return 0;
}
