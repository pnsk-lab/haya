#include "check.h"

/* If an aggregate runs out of registers, its entire value is placed on
   the stack. Every register provisionally assigned to it remains free. */
typedef struct { long i, j; } II;
typedef struct { double x, y; } DD;
typedef struct { long i; double x; } ID;
typedef struct { double x; long i; } DI;

int gp(long, long, long, long, long, II, long, long);
int fp(double, double, double, double, double, double, double, DD, double, double);
int no_gp(long, long, long, long, long, long, DI, double);
int no_fp(double, double, double, double, double, double, double, double, ID, long);

#ifdef ABI_CALLER
int main(void)
{
    II ii = { 0x123456789L, -73 };
    DD dd = { 1.25, -2.5 };
    DI di = { 6.75, -400 };
    ID id = { -31, 7.25 };
    CHECK(gp(1, 2, 3, 4, 5, ii, 91, -17));
    CHECK(fp(1, 2, 3, 4, 5, 6, 7, dd, 8.75, -9.25));
    CHECK(no_gp(1, 2, 3, 4, 5, 6, di, 11.5));
    CHECK(no_fp(1, 2, 3, 4, 5, 6, 7, 8, id, 95));
    return 0;
}
#else
int gp(long a, long b, long c, long d, long e, II p, long f, long g)
{
    return a == 1 && b == 2 && c == 3 && d == 4 && e == 5 &&
           p.i == 0x123456789L && p.j == -73 && f == 91 && g == -17;
}

int fp(double a, double b, double c, double d, double e, double f, double g,
       DD p, double h, double i)
{
    return a == 1 && b == 2 && c == 3 && d == 4 && e == 5 && f == 6 &&
           g == 7 && p.x == 1.25 && p.y == -2.5 && h == 8.75 && i == -9.25;
}

int no_gp(long a, long b, long c, long d, long e, long f, DI p, double x)
{
    return a == 1 && b == 2 && c == 3 && d == 4 && e == 5 && f == 6 &&
           p.x == 6.75 && p.i == -400 && x == 11.5;
}

int no_fp(double a, double b, double c, double d, double e, double f,
          double g, double h, ID p, long x)
{
    return a == 1 && b == 2 && c == 3 && d == 4 && e == 5 && f == 6 &&
           g == 7 && h == 8 && p.i == -31 && p.x == 7.25 && x == 95;
}
#endif
