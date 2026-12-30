#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

static int stage;
__attribute__((constructor)) static void begin(void) { stage = 1; }
static void last(void) {
    if (stage != 3)
        _Exit(__LINE__);
    stage = 4;
}
static void first(void) { stage++; }
__attribute__((destructor)) static void done(void) {
    if (stage >= 2 && stage != 4)
        _Exit(__LINE__);
}

static int cmp(const void *pa, const void *pb) {
    int a = *(const int *)pa, b = *(const int *)pb;
    return (a > b) - (a < b);
}

int main(int argc, char **argv, char **envp) {
    CHECK(stage == 1 && argc >= 1 && argv[0] && envp == environ);
    CHECK(setenv("HAYA_RT_ENV", "first", 1) == 0);
    CHECK(setenv("HAYA_RT_ENV", "second", 0) == 0);
    CHECK(!strcmp(getenv("HAYA_RT_ENV"), "first"));
    CHECK(unsetenv("HAYA_RT_ENV") == 0 && !getenv("HAYA_RT_ENV"));

    /* Fill several slabs, then mix holes, in-place growth and new mappings. */
    static unsigned char *blocks[4800];
    for (size_t i = 0; i < 4800; i++) {
        unsigned char *p = calloc(24, 1);
        CHECK(p && !((uintptr_t)p & 15) && p[0] == 0 && p[23] == 0);
        memset(p, (int)i, 24);
        blocks[i] = p;
    }
    for (size_t i = 0; i < 4800; i += 2)
        free(blocks[i]);
    for (size_t i = 1; i < 4800; i += 2) {
        unsigned char *p = realloc(blocks[i], i % 127 == 1 ? 8192 : 32);
        CHECK(p && p[0] == (unsigned char)i && p[23] == (unsigned char)i);
        free(p);
    }
    void *p = NULL;
    CHECK(posix_memalign(&p, 16384, 513) == 0 && !((uintptr_t)p & 16383));
    memset(p, 7, 513);
    free(p);
    volatile size_t too_many = SIZE_MAX / 3 + 1;
    errno = 0;
    CHECK(!calloc(too_many, 3) && errno == ENOMEM);

    int values[] = {3, INT_MIN, 4, 1, -2, 9, 3, INT_MAX};
    qsort(values, 8, sizeof(int), cmp);
    for (int i = 1; i < 8; i++)
        CHECK(values[i-1] <= values[i]);
    int key = -2;
    CHECK(bsearch(&key, values, 8, sizeof(int), cmp) == &values[1]);
    key = -3;
    CHECK(!bsearch(&key, values, 8, sizeof(int), cmp));

    char *end;
    CHECK(strtol("  -0x15g", &end, 0) == -21 && *end == 'g');
    CHECK(strtoumax("zz", &end, 36) == 1295 && !*end);
    CHECK(strtoll("-9223372036854775808", NULL, 10) == LLONG_MIN);
    errno = 0;
    CHECK(strtoul("184467440737095516160!x", &end, 10) == ULONG_MAX);
    CHECK(errno == ERANGE && *end == '!');

    CHECK(atexit(last) == 0 && atexit(first) == 0);
    stage = 2;
    return 0;
}
