/* No hosted functions are required. This also checks the type Haya
   binds when a freestanding project declares its own va_list. */
#include <stdarg.h>

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
#define IS(expr, type) __builtin_types_compatible_p(__typeof__(expr), type)

struct pair { int x; unsigned char y; };
struct state { int pad; va_list cursor; };
struct tag { char a; int words[4]; };

#if defined(__ILP32__)
_Static_assert(__builtin_types_compatible_p(__builtin_va_list, char *), "i386 cursor");
_Static_assert(sizeof(va_list) == 4, "i386 cursor size");
_Static_assert(IS(__builtin_bswap64(0), unsigned long long), "i386 bswap64");
_Static_assert(IS(__builtin_object_size((void *)0, 0), unsigned int), "object size");
_Static_assert(IS(__builtin_strlen("a"), unsigned int), "string length");
_Static_assert(IS(__builtin_offsetof(struct tag, words[3]), unsigned int), "offset");
#endif
_Static_assert(__builtin_bswap64(0x0102030405060708ULL) == 0x0807060504030201ULL,
               "all eight bytes participate in byte swap");

static int check_cursor(va_list cursor, int *p) {
    CHECK(va_arg(cursor, int) == -7);
    CHECK(va_arg(cursor, int *) == p);
    CHECK(va_arg(cursor, unsigned long long) == 0xfedcba9876543210ULL);
    struct pair value = va_arg(cursor, struct pair);
    CHECK(value.x == -600 && value.y == 219);
    CHECK(va_arg(cursor, long) == 987654321L);
    return 0;
}

static int check_arguments(int *p, int count, ...) {
    struct state s;
    va_start(s.cursor, count);
    va_list copy;
    va_list *slot = &copy;
    va_copy(*slot, s.cursor);
    CHECK(check_cursor(copy, p) == 0);
    va_end(copy);
    CHECK(check_cursor(s.cursor, p) == 0);
#if defined(__ILP32__)
    /* Passing a pointer cursor by value leaves the caller's cursor intact. */
    CHECK(va_arg(s.cursor, int) == -7);
    CHECK(va_arg(s.cursor, int *) == p);
#endif
    va_end(s.cursor);
    return 0;
}

int main(void) {
    int x = 0;
    struct pair arg = { -600, 219 };
    CHECK(check_arguments(&x, 5, (signed char)-7, &x, 0xfedcba9876543210ULL,
                          arg, 987654321L) == 0);
    char bytes[8];
    unsigned long long unknown = __builtin_object_size(bytes + x++, 0);
    CHECK(x == 0 && unknown == (__typeof__(sizeof(0)))-1);
    return 0;
}
