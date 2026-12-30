#include "check.h"

typedef struct { unsigned char v[3]; } Tint;
typedef struct { unsigned char v[9]; } Code;
typedef struct { long x, y; } Pair;

Tint rotate(Tint);
Code recolor(Code, Tint, Tint);
Pair pair(Pair, long);

#ifdef ABI_CALLER
int main(void)
{
    Tint rgb = {{ 25, 125, 225 }};
    Tint alt = rotate(rgb);
    CHECK(alt.v[0] == 125 && alt.v[1] == 225 && alt.v[2] == 25);
    Code text[3] = { {{ 91 }}, {{ 1,2,3,4,5,6,7,8,9 }}, {{ 77 }} };
    text[1] = recolor(text[1], rgb, alt);
    CHECK(text[1].v[0] == 25 && text[1].v[1] == 125 && text[1].v[2] == 225);
    CHECK(text[1].v[3] == 4 && text[1].v[4] == 5 && text[1].v[5] == 6);
    CHECK(text[1].v[6] == 125 && text[1].v[7] == 225 && text[1].v[8] == 34);
    /* Storing two full registers for a nine-byte return would corrupt text[2]. */
    CHECK(text[0].v[0] == 91 && text[2].v[0] == 77);
    Pair p = { 0x123456789abL, -0x100000001L };
    Pair q = pair(p, 5);
    CHECK(q.x == -0x100000006L && q.y == 0x123456789b0L);
    return 0;
}
#else
Tint rotate(Tint t)
{
    Tint u = {{ t.v[1], t.v[2], t.v[0] }};
    return u;
}

Code recolor(Code c, Tint a, Tint b)
{
    for (int i = 0; i < 3; ++i) c.v[i] = a.v[i];
    c.v[6] = b.v[0];
    c.v[7] = b.v[1];
    c.v[8] += b.v[2];
    return c;
}

Pair pair(Pair p, long n)
{
    Pair q = { p.y - n, p.x + n };
    return q;
}
#endif
