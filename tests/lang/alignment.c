#include <stdint.h>
#include <stddef.h>
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct Aligned {
    char tag;
    _Alignas(32) int value;
    short last;
};

_Alignas(64) static unsigned char data[17];
_Static_assert(_Alignof(struct Aligned) == 32, "over-aligned type");
_Static_assert(offsetof(struct Aligned, value) == 32, "over-aligned field");
_Static_assert(sizeof(struct Aligned) == 64, "tail padding");

static int aligned(const void *p, uintptr_t alignment)
{
    return (uintptr_t)p % alignment == 0;
}

int main(void)
{
    _Alignas(32) int local = 5;
    _Alignas(long) char bytes[3];
    _Alignas(0) int natural = 7;
    struct Aligned a[2] = { { 'a', 3, 4 }, { 'b', 5, 6 } };
    CHECK(aligned(data, 64));
    CHECK(aligned(&local, 32));
    CHECK(aligned(bytes, _Alignof(long)));
    CHECK(aligned(&natural, _Alignof(int)));
    CHECK(aligned(&a[0], 32) && aligned(&a[1].value, 32));
    CHECK(a[0].value + a[1].last == 9);
    CHECK(local + natural == 12);
    return 0;
}
