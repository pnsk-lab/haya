#include <complex.h>
#include <stdarg.h>

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
typedef float _Complex F;
typedef double _Complex D;
typedef long double _Complex L;
typedef struct { F z; long k; } Mixed;
typedef struct { float first; F middle; float last; } Across;
typedef struct { D a; F b; } Large;

F small(F, int, F);
D spill(double, double, double, double, double, double, double, D, F, D);
L extended(L, long);
Mixed pair(Mixed, F);
Across cross(Across);
Large grow(D, Mixed);
int variadic(D, long, ...);

#ifdef ABI_CALLER
int main(void) {
    F f = CMPLXF(1, -3), g = CMPLXF(5, 8);
    D d = CMPLX(11, -13), e = CMPLX(17, 19);
    CHECK(small(f, 2, g) == CMPLXF(8, 5));
    CHECK(spill(1, 2, 3, 4, 5, 6, 7, d, f, e) == CMPLX(57, 3));

    /* Distinguish a true long double return from two rounded doubles.
       Repeated nested calls must keep the x87 stack balanced. */
    L x = CMPLXL(0x1.000000000000001p0L, -0x1.000000000000002p0L);
    CHECK(extended(x, 0) == CMPLXL(__imag__ x, __real__ x));
    for (int i = 0; i < 24; i++)
        CHECK(extended(extended(x, 0), 0) == x);

    Mixed m = { f, 41 }, n = pair(m, g);
    CHECK(n.k == 42 && n.z == CMPLXF(6, 5));
    Across a = { 2, f, 7 };
    Across b = cross(a);
    CHECK(b.first == 7 && b.middle == CMPLXF(3, -3) && b.last == 2);
    Large r = grow(d, m);
    CHECK(r.a == CMPLX(52, -13) && r.b == f);
    CHECK(variadic(d, 81L, f, e, x, m, 29.0, d, g, x, 91L) == 0);
    return 0;
}
#else
F small(F a, int n, F b) { return a + b + n; }

/* Only one XMM register remains. Put the entire D on the stack and
   leave that register available for the F argument that follows it. */
D spill(double a, double b, double c, double d, double e, double f,
        double g, D first, F tail, D last) {
    return first + tail + last + (a + b + c + d + e + f + g);
}

L extended(L x, long k) { return CMPLXL(__imag__ x, __real__ x + k); }
Mixed pair(Mixed m, F z) { m.z += z; m.k++; return m; }
Across cross(Across a) {
    return (Across){ a.last, a.middle + a.first, a.first };
}
Large grow(D d, Mixed m) { return (Large){ d + m.k, m.z }; }

int variadic(D d, long marker, ...) {
    va_list ap;
    va_start(ap, marker);
    F f = va_arg(ap, F);        /* Complex float is not promoted. */
    D e = va_arg(ap, D);
    L x = va_arg(ap, L);
    Mixed m = va_arg(ap, Mixed);
    double v = va_arg(ap, double);
    D stack = va_arg(ap, D);
    F last = va_arg(ap, F);    /* Last available SSE slot. */
    L y = va_arg(ap, L);
    long tail = va_arg(ap, long);
    va_end(ap);
    CHECK(marker == 81 && f == CMPLXF(1, -3) && e == CMPLX(17, 19));
    CHECK(m.k == 41 && m.z == f && v == 29 && stack == d);
    CHECK(last == CMPLXF(5, 8) && tail == 91 && x == y);
    CHECK(__real__ x == 0x1.000000000000001p0L && __imag__ x == -0x1.000000000000002p0L);
    return 0;
}
#endif
