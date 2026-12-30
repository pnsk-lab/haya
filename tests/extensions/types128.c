#include <stddef.h>
#include <stdint.h>

typedef signed __int128 i128;
typedef unsigned __int128 u128;
typedef int signed_ti __attribute__((mode(TI)));
typedef unsigned int unsigned_ti __attribute__((mode(TI)));

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
#define TYPE(expr, T) _Static_assert(_Generic((expr), T: 1, default: 0), #expr)

_Static_assert(sizeof(i128) == 16 && _Alignof(i128) == 16, "signed 128-bit integer");
_Static_assert(sizeof(u128) == 16 && _Alignof(u128) == 16, "unsigned 128-bit integer");
_Static_assert(__builtin_types_compatible_p(i128, signed_ti), "signed TI mode");
_Static_assert(__builtin_types_compatible_p(u128, unsigned_ti), "unsigned TI mode");
_Static_assert(!__builtin_types_compatible_p(u128, i128), "distinct signedness");
_Static_assert(!__builtin_types_compatible_p(i128, long long), "distinct rank");

TYPE(+(i128)0, i128);
TYPE(~(u128)0, u128);
TYPE((i128)0 + 1ULL, i128);
TYPE(1UL - (i128)0, i128);
TYPE((u128)1 * -1LL, u128);
TYPE((i128)2 / (u128)1, u128);
TYPE((u128)1 & (i128)0, u128);
TYPE((i128)1 << 99u, i128);
TYPE(1u << (i128)3, unsigned);
TYPE(1 ? (i128)1 : 1ULL, i128);
TYPE(1 ? (i128)1 : (u128)0, u128);
TYPE((i128)0 + 1.0f, float);
TYPE(1.0 + (u128)0, double);
TYPE((u128)0 + 1.0L, long double);
TYPE((i128)0 + (float _Complex)1, float _Complex);
TYPE((u128)0 + (double _Complex)1, double _Complex);

struct natural { char a; i128 b; unsigned short c; };
struct __attribute__((packed)) packed { char a; u128 b; unsigned short c; };
union mixed { char tag; u128 value; double d; };
struct bits { char a; u128 b : 64; unsigned c : 3; char tail; };
struct crossing { long a; int b; u128 c : 64; char tail; };
struct neighbors { unsigned lo : 3; u128 wide : 64; i128 sign : 61; char tail; };

_Static_assert(offsetof(struct natural, b) == 16, "aligned member");
_Static_assert(offsetof(struct natural, c) == 32, "trailing member");
_Static_assert(sizeof(struct natural) == 48, "tail padding");
_Static_assert(offsetof(struct packed, b) == 1, "packed member");
_Static_assert(sizeof(struct packed) == 19 && _Alignof(struct packed) == 1, "packed record");
_Static_assert(sizeof(union mixed) == 16 && _Alignof(union mixed) == 16, "union");
_Static_assert(offsetof(struct bits, tail) == 10, "bit-field shares a 16-byte unit");
_Static_assert(sizeof(struct bits) == 16 && _Alignof(struct bits) == 16, "bit-field layout");
_Static_assert(offsetof(struct crossing, tail) == 24, "fresh bit-field unit");
_Static_assert(offsetof(struct neighbors, tail) == 16, "full bit-field unit");

int main(void) {
    i128 a[3];
    const i128 *p = a;
    TYPE(a + 1, i128 *);
    TYPE(p + 1, const i128 *);
    CHECK((uintptr_t)a % 16 == 0);
    CHECK((uintptr_t)&a[2] - (uintptr_t)a == 32);
    CHECK((p + 2) - a == 2);
    CHECK(sizeof(a) == 48);

    /* The 64-bit field spans nine bytes. Both boundary bytes are shared. */
    struct neighbors bits = {3, 0x87654321abcdef01ULL, -12345678123LL, 42};
    CHECK(bits.wide == 0x87654321abcdef01ULL);
    bits.wide = 0xffffffffffffffffULL;
    ++bits.wide;
    CHECK(bits.wide == 0 && bits.lo == 3 && bits.sign == -12345678123LL);
    bits.sign += 123;
    bits.wide ^= 0xaabbccddeeff1122ULL;
    CHECK(bits.wide == 0xaabbccddeeff1122ULL && bits.sign == -12345678000LL);
    CHECK(bits.lo == 3 && bits.tail == 42);
    return 0;
}
