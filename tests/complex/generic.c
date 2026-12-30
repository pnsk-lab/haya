#include <tgmath.h>

#define KIND(x) _Generic((x), float complex: 1, double complex: 2, long double complex: 3, \
                         float: 4, double: 5, long double: 6, default: 0)

_Static_assert(KIND(cos(I)) == 1 && KIND(cos(0.0f)) == 4, "type domain");
_Static_assert(KIND(pow(I, 2)) == 2, "integer counts as double");
_Static_assert(KIND(pow(2.0L, I)) == 3, "higher real rank");
_Static_assert(KIND(fabs(I)) == 4 && KIND(fabs(CMPLXL(1, 2))) == 6, "magnitude");
_Static_assert(KIND(creal(CMPLXL(1, 2))) == 6 && KIND(conj(1.0f)) == 1, "complex family");

int main(void) {
    float complex a[] = { CMPLXF(3, -4), CMPLXF(2, 5) };
    int i = 0;
    if (fabs(a[i++]) != 5 || i != 1) return __LINE__;
    if (conj(a[i++]) != CMPLXF(2, -5) || i != 2) return __LINE__;
    if (sqrt(CMPLXL(-9, 0)) != 3 * I) return __LINE__;
    double (*part)(double complex) = &cimag;
    if (part(1.0 - 5.0 * I) != -5) return __LINE__;
    return 0;
}
