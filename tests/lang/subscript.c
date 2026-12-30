#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stddef.h>
#include <limits.h>
#ifdef __linux__
#include <sys/mman.h>
#endif

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct Item { signed char tag; unsigned char code; short delta; unsigned value; };

static long scan(struct Item *p, int i, unsigned j)
{
    return p[i].tag + p[j].code + p[(long)i].delta + (long)p[(size_t)j].value;
}

static unsigned next(unsigned *i)
{
    return (*i)++;
}

#if defined(__linux__) && defined(MAP_NORESERVE)
/* Exercise a displacement beyond signed disp32 and a high-bit unsigned
   index. Only the first and last pages of this sparse mapping are used. */
struct Span { unsigned char bytes[0x80000010UL]; int value; };

static int wide(struct Span *p, size_t k, int i, unsigned j)
{
    unsigned char *a = p[k].bytes;
    unsigned char *end = a + sizeof p[k].bytes;
    CHECK((unsigned char *)&p[k].value == (unsigned char *)p + offsetof(struct Span, value));
    p[k].value = 31;
    a[16] = 9;
    a[(size_t)j] = 13;
    CHECK(end[i] == 9 && a[j] == 13 && p->value == 31);
    CHECK(++end[i] == 10 && (p[k].value += a[j]) == 44);
    CHECK(a[16] == 10 && p[k].value == 44);
    return 0;
}
#endif

int main(void)
{
    struct Item items[] = { { -11, 4, -321, 0 }, { 0 }, { 0, 245, 0, 0xf0000001U } };
    CHECK(scan(items + 1, -1, 1) == 0xf0000001L - 87);
    struct Flags { unsigned low : 5; signed int step : 6; unsigned high : 9; };
    struct Flags grid[2][3] = { [1][2] = { 30, -11, 507 } };
    struct Flags (*rows)[3] = grid + 1;
    int r = 0;
    unsigned c = 2;
    CHECK((rows[r++][next(&c)].low += 5) == 3);
    CHECK(r == 1 && c == 3);
    CHECK(grid[r][--c].step++ == -11);
    CHECK(c == 2 && grid[1][2].step == -10);
    CHECK(grid[1][2].low == 3 && grid[1][2].high == 507);
#if defined(__linux__) && defined(MAP_NORESERVE)
    struct Span *p = mmap(NULL, sizeof *p, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p != MAP_FAILED) {
        int result = wide(p, 0, INT_MIN, 1U << 31);
        CHECK(munmap(p, sizeof *p) == 0);
        if (result) return result;
    }
#endif
    return 0;
}
