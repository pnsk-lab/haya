#include "check.h"
#include <stdarg.h>

/* Even a nine-byte object travels in memory if it has an unaligned field. */
#pragma pack(push, 1)
typedef struct { unsigned char key; double value; } Packed;
typedef union { unsigned short n : 10; } PackedBits;
typedef struct { short value; char key; } Trio;
#pragma pack(pop)
typedef struct { char lead; PackedBits bits; } Odd;
typedef struct { Trio rows[2]; } Table;
typedef struct { _Alignas(32) long key; double value; } Aligned;
typedef union { long double x; long tag; } Partial;
typedef union { long double x; unsigned long words[2]; } Whole;
typedef union { unsigned long words[2]; Partial part; } Nested;

Packed bump(Packed, long, double);
Aligned combine(long, long, long, long, long, long, Aligned, int, ...);
Partial increase(Partial, long);
Whole swap(Whole, long);
Nested adjust(Nested, long);
int packed_args(Odd, Table, long);

#ifdef ABI_CALLER
int main(void)
{
    CHECK(sizeof(Packed) == 9 && sizeof(Aligned) == 32);
    Packed p = {29, -12.5};
    Packed q = bump(p, 5, 16.25);
    CHECK(q.key == 34 && q.value == 3.75);

    Aligned a = {19, 3.5}, b = {71, 0.125};
    Aligned c = combine(1, 2, 3, 4, 5, 6, a, 7, b, 8L);
    CHECK(c.key == 126 && c.value == 3.625);

    Partial part = {.x = 5.75L};
    Partial next = increase(part, 7);
    CHECK(next.x == 12.75L);
    Whole w = {.words = {0x112233445566UL, 11}};
    Whole z = swap(w, 3);
    CHECK(z.words[0] == 14 && z.words[1] == 0x112233445566UL);
    Nested n = {.words = {41, 29}};
    Nested m = adjust(n, 17);
    CHECK(m.words[0] == 41 && m.words[1] == 46);
    Odd v = {12, {973}};
    Table t = {{{-2311, 7}, {25917, 11}}};
    CHECK(packed_args(v, t, 91));
    return 0;
}
#else
Packed bump(Packed p, long key, double offset)
{
    p.key += key;
    p.value += offset;
    return p;
}

/* A hidden result pointer leaves room for five named GP arguments. The
   sixth goes on the stack before the first 32-byte aligned argument. */
Aligned combine(long a, long b, long c, long d, long e, long f,
                Aligned first, int g, ...)
{
    va_list ap;
    va_start(ap, g);
    Aligned second = va_arg(ap, Aligned);
    long last = va_arg(ap, long);
    va_end(ap);
    first.key += a+b+c+d+e+f+g+second.key+last;
    first.value += second.value;
    return first;
}

/* With only one integer half, the trailing X87UP has no X87 partner and
   forces MEMORY. Covering both halves instead uses two GP registers. */
Partial increase(Partial p, long n)
{
    p.x += n;
    return p;
}

Whole swap(Whole w, long n)
{
    unsigned long old = w.words[0];
    w.words[0] = w.words[1] + n;
    w.words[1] = old;
    return w;
}

/* The inner Partial is classified before its containing union. */
Nested adjust(Nested v, long n)
{
    v.words[1] += n;
    return v;
}

/* Odd has an unaligned union alternative. The packed record array in
   Table uses the first element's integer class for its whole eightbyte. */
int packed_args(Odd v, Table t, long n)
{
    return v.lead == 12 && v.bits.n == 973 && n == 91 &&
           t.rows[0].value == -2311 && t.rows[0].key == 7 &&
           t.rows[1].value == 25917 && t.rows[1].key == 11;
}
#endif
