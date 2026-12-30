#include "check.h"

double weave(float, long, double, unsigned, double, int, float, double, long,
             int, float, int, double, int, double, double, float, long);
float shift(float, double);
double apply(double (*)(double, float), double, float);

#ifdef ABI_CALLER
static double combine(double x, float y) { return x + 3*y; }

int main(void)
{
    double value = weave(1.25f, 11, 2.5, 12, 3.75, 13, 4.25f, 5.5, 14,
                         15, 6.75f, 16, 7.25, 17, 8.5, 9.75,
                         shift(10.5f, 0.25), 18);
    CHECK(value == 4294967296.125);
    CHECK(shift(-16.25f, 1.5) == -17.75f);
    CHECK(apply(combine, 50.5, -3.25f) == 40.75);
    return 0;
}
#else
/* Six INTEGER and eight SSE registers are exhausted independently.
   The four stack arguments are integer, double, float, integer. */
double weave(float a, long k1, double b, unsigned k2, double c, int k3,
             float d, double e, long k4, int k5, float f, int k6, double g,
             int k7, double h, double i, float j, long k8)
{
    if (a != 1.25f || b != 2.5 || c != 3.75 || d != 4.25f || e != 5.5 ||
        f != 6.75f || g != 7.25 || h != 8.5 || i != 9.75 || j != 10.25f)
        return -1;
    if (k1 != 11 || k2 != 12 || k3 != 13 || k4 != 14 || k5 != 15 ||
        k6 != 16 || k7 != 17 || k8 != 18)
        return -2;
    return 4294967296.125;
}

float shift(float x, double y) { return x - y; }
double apply(double (*fn)(double, float), double x, float y) { return fn(x, y); }
#endif
