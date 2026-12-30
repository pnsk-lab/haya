#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

static int matches(const char *expected, const char *fmt, ...) {
    char s[256];
    va_list ap, copy;
    va_start(ap, fmt);
    va_copy(copy, ap);
    int length = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    int written = vsnprintf(s, sizeof(s), fmt, ap);
    va_end(ap);
    return written == length && length == (int)strlen(expected) && !strcmp(s, expected);
}

static int limited(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int length = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return length;
}

int main(void) {
    CHECK(matches("file.c:17:9: bad token", "%.*s:%d:%td: %s",
                  6, "file.c.tmp", 17, (ptrdiff_t)9, "bad token"));
    CHECK(matches("-128 -32768 -2147483648", "%hhd %hd %i", -128, -32768, INT_MIN));
    CHECK(matches("-9223372036854775808 -9223372036854775808 %", "%ld %lld %%",
                  LONG_MIN, LLONG_MIN));
    CHECK(matches("18446744073709551615 123456 0x440", "%zu %ju %p",
                  SIZE_MAX, (uintmax_t)123456, (void *)(uintptr_t)0x440));
    CHECK(matches("0x0000ab 017 00FF [+0012] 0:", "%#08x %#o %04X [%+05d] %#.0o:%.0u",
                  171u, 15u, 255u, 12, 0u, 0u));
    CHECK(matches("[abc    ][    +0025]", "[%*.*s][%+9.4d]", -7, 3, "abcde", 25));
    CHECK(matches("2 4 -0.000 1.250 1e+01", "%.0f %.0f %.3f %#.4g %.1g",
                  2.5, 3.5, -0., 1.25, 9.99));
    CHECK(matches("0x1.8p+0 1.250e-02 0.10000000000000001", "%a %.3e %.17g",
                  1.5, .0125, .1));
    CHECK(matches("3.645200e-4951 0.100000000000000000001 0x8p-3",
                  "%Le %.21Lf %La", 0x1p-16445L, .1L, 1.L));
    CHECK(matches("1 2 3 4 5 6 7 8 9 10 11 end",
                  "%g %g %g %g %g %g %g %g %g %Lg %u %s",
                  1., 2., 3., 4., 5., 6., 7., 8., 9., 10.L, 11u, "end"));

    char buf[8];
    int saved;
    const char *name = "abcde";
    CHECK(snprintf(buf, sizeof(buf), "%s%n", name, &saved) == 5);
    CHECK(saved == 5 && !strcmp(buf, name));
    CHECK(limited(buf, sizeof(buf), "%s:%04d%n", name, 42, &saved) == 10);
    CHECK(saved == 10 && !strcmp(buf, "abcde:0"));
    CHECK(snprintf(buf, sizeof(buf), "A%cB", 0) == 3 && !memcmp(buf, "A\0B", 4));

    char *allocated = NULL;
    CHECK(asprintf(&allocated, "%01024x:%d", 0xabu, 42) == 1027);
    CHECK(allocated && allocated[0] == '0' && !strcmp(allocated + 1022, "ab:42"));
    free(allocated);
    return 0;
}
