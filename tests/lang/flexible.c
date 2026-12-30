#include <stddef.h>
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct Packet {
    int kind;
    int count;
    unsigned char payload[];
};

struct Samples {
    char tag;
    double values[];
};

_Static_assert(sizeof(struct Packet) == 8, "no bytes reserved for flexible member");
_Static_assert(offsetof(struct Packet, payload) == 8, "payload offset");
_Static_assert(sizeof(struct Samples) == 8, "alignment before flexible member");
_Static_assert(_Alignof(struct Samples) == _Alignof(double), "element alignment");

int main(void)
{
    struct Packet empty = { 42, 0 };
    struct Packet copy = empty;
    CHECK(copy.kind == 42 && copy.count == 0);
    CHECK(sizeof copy == offsetof(struct Packet, payload));
    return 0;
}
