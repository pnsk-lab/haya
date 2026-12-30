#include "check.h"
#include <stdint.h>

/* C11 keeps an array in a returned struct alive through the full expression.
   Here several argument values refer to different such arrays at once. */
typedef struct { long v[2]; } Pair;
typedef struct { long v[5]; } Row;
typedef struct { const long *p; } View;

Pair pair(long);
Row row(long);
const long *base(const long *);
View view(const long *);
int read_all(const long *, View, const long *, View);
int keep(const long **, const long *);
int inspect(const long *);
uintptr_t bits(const void *);
int check_two(const long *, const long *);

#ifdef ABI_CALLER
int main(void)
{
    CHECK(read_all(base(pair(7).v), view(row(13).v),
                   base(row(31).v), view(pair(79).v)));
    /* Scalar results can retain references too. A sequence point inside
       && or a comma expression does not end the enclosing expression. */
    const long *p;
    CHECK(keep(&p, row(11).v) && inspect(row(77).v) && p[0] == 11);
    CHECK((keep(&p, row(11).v), inspect(row(77).v), p[0] == 11));
    CHECK(check_two((const void *)bits(row(11).v),
                    (const void *)bits(row(77).v)));
    return 0;
}
#else
Pair pair(long x)
{
    Pair result = {{x, x+1}};
    return result;
}

Row row(long x)
{
    Row result = {{x, x+1, x+2, x+3, x+4}};
    return result;
}

const long *base(const long *p) { return p; }
View view(const long *p)
{
    View result = {p};
    return result;
}

int read_all(const long *a, View b, const long *c, View d)
{
    return a[0] == 7 && a[1] == 8 && b.p[0] == 13 && b.p[4] == 17 &&
           c[0] == 31 && c[4] == 35 && d.p[0] == 79 && d.p[1] == 80;
}

int keep(const long **out, const long *p)
{
    *out = p;
    return 1;
}

int inspect(const long *p) { return p[0] == 77; }
uintptr_t bits(const void *p) { return (uintptr_t)p; }
int check_two(const long *a, const long *b)
{
    return a[0] == 11 && b[0] == 77;
}
#endif
