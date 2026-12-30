#include "check.h"

typedef struct { float x, y; } Vec2;
typedef struct { Vec2 pt; float weight; } Sample;
typedef struct { int tag; float scale; double value; } Left;
typedef struct { double value; int tag; float scale; } Right;
typedef union { double x; unsigned long raw; } Number;
typedef struct { double x, y; } Point;

Sample move(Sample, Vec2);
Right flip(Left);
Left undo(Right);
Point offset(Point, Number);

#ifdef ABI_CALLER
int main(void)
{
    Sample s = { { 1.25f, -2.5f }, 3.5f };
    Vec2 d = { 12.5f, 6.25f };
    Sample t = move(s, d);
    CHECK(t.pt.x == 13.75f && t.pt.y == 3.75f && t.weight == -3.5f);
    Left l = { 23, 1.25f, 125.5 };
    Right r = flip(l);
    CHECK(r.value == 156.875 && r.tag == -23 && r.scale == 1.25f);
    Left u = undo(r);
    CHECK(u.tag == 23 && u.scale == l.scale && u.value == l.value);
    Point p = { 29.125, -8.0 };
    Number n;
    n.x = 0.5;
    p = offset(p, n);
    CHECK(p.x == 29.625 && p.y == -8.5);
    return 0;
}
#else
/* Nested float members occupy two SSE registers. */
Sample move(Sample s, Vec2 d)
{
    s.pt.x += d.x;
    s.pt.y += d.y;
    s.weight = -s.weight;
    return s;
}

/* The integer and float in the same eightbyte merge to class INTEGER. */
Right flip(Left l)
{
    Right r = { l.value * l.scale, -l.tag, l.scale };
    return r;
}

Left undo(Right r)
{
    Left l = { -r.tag, r.scale, r.value / r.scale };
    return l;
}

/* The union has class INTEGER even while its active member is double. */
Point offset(Point p, Number n)
{
    p.x += n.x;
    p.y -= n.x;
    return p;
}
#endif
