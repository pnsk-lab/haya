#include <fenv.h>
#include <float.h>
#include <math.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

int main(void) {
    fenv_t saved;
    CHECK(fegetenv(&saved) == 0);
    CHECK(fesetround(FE_DOWNWARD) == 0 && fegetround() == FE_DOWNWARD);
    CHECK(fesetenv(&saved) == 0);
    CHECK(isinf(INFINITY) && isnan(NAN) && isfinite(DBL_MAX));
    CHECK(signbit(-0.0) && !signbit(0.0));
    CHECK(fpclassify(NAN) == FP_NAN && fpclassify(HUGE_VAL) == FP_INFINITE);
    CHECK(fpclassify(-0.0) == FP_ZERO && fpclassify(FLT_MIN) == FP_NORMAL);
    CHECK(fpclassify(FLT_TRUE_MIN) == FP_SUBNORMAL);
    CHECK(fpclassify(DBL_TRUE_MIN) == FP_SUBNORMAL);
    CHECK(fpclassify(LDBL_TRUE_MIN) == FP_SUBNORMAL);
    CHECK(isnormal(FLT_MIN) && isnormal(LDBL_MIN));
    CHECK(isunordered(NAN, 1.0) && !islessgreater(NAN, 1.0));
    double a = 1.0, b = 2.0;
    CHECK(islessgreater(a++, b++));
    CHECK(a == 2.0 && b == 3.0);
    CHECK(isunordered(NAN, b++) && b == 4.0);
    CHECK(fabs(sin(M_PI / 2.0) - 1.0) < DBL_EPSILON);
    return 0;
}
