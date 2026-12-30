#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <iso646.h>
#include <limits.h>
#include <stdalign.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Re-inclusion must change the expansion of assert. */
#define NDEBUG
#include <assert.h>
static int suppressed(void) {
    int n = 0;
    assert(++n);
    return n;
}
#undef NDEBUG
#include <assert.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)
struct sample { char c; long n; };
static_assert(offsetof(struct sample, n) == 8, "LP64 offset");
static_assert(alignof(max_align_t) == 16, "maximum alignment");
static_assert(SIZE_MAX == UINT64_MAX, "size_t range");

static int format(char *out, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out, cap, fmt, ap);
    va_end(ap);
    return n;
}

int main(void) {
    bool b = true and not false;
    CHECK(b && suppressed() == 0);
    int n = 0;
    assert(++n == 1);
    CHECK(n == 1 && isalpha('A') && !isdigit('A') && toupper('q') == 'Q');
    errno = 0;
    char *rest = NULL;
    CHECK(strtol("9223372036854775808.", &rest, 10) == LONG_MAX);
    CHECK(errno == ERANGE && *rest == '.');
    char buf[32];
    CHECK(format(buf, sizeof buf, "%" PRIx64, UINT64_C(0xfedcba9876543210)) == 16);
    CHECK(!strcmp(buf, "fedcba9876543210"));
    uint64_t value = 0;
    CHECK(sscanf(buf, "%" SCNx64, &value) == 1);
    CHECK(value == UINT64_C(0xfedcba9876543210));
    imaxdiv_t parts = imaxdiv(-17, 4);
    CHECK(parts.quot == -4 && parts.rem == -1);
    return 0;
}
