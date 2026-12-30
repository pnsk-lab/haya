#include <stddef.h>
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct Fields { char a; long b; short c; };
union Choice { char byte; short code; long data; };
struct Object { int tag; struct Fields item[2]; union Choice value; };

_Static_assert(sizeof(struct Fields) == 24, "tail padding");
_Static_assert(_Alignof(struct Fields) == 8, "natural alignment");
_Static_assert(offsetof(struct Fields, a) == 0, "first member");
_Static_assert(offsetof(struct Fields, b) == 8, "internal padding");
_Static_assert(offsetof(struct Fields, c) == 16, "short offset");
_Static_assert(_Alignof(union Choice) == 8, "union alignment");
_Static_assert(sizeof(union Choice) == 8, "largest union member");
_Static_assert(offsetof(struct Object, item) == 8, "nested array");
_Static_assert(offsetof(struct Object, value) == 56, "after array");

int main(void)
{
    struct Object obj = { 0 };
    _Static_assert(sizeof obj == 64, "nested size");
    CHECK(_Alignof(char[9]) == 1);
    CHECK(_Alignof(short) == 2);
    CHECK(_Alignof(int) == 4);
    CHECK(_Alignof(long long) == 8);
    CHECK(_Alignof(void *) == 8);
    CHECK((void *)&obj == (void *)&obj.tag);
    CHECK((void *)&obj.value == (void *)&obj.value.data);
    CHECK((char *)&obj.item[1].c == (char *)&obj + 48);
    return 0;
}
