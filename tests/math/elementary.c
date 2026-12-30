#include <errno.h>
#include <float.h>
#include <limits.h>
#include <math.h>

#define CHECK(test) do { if (!(test)) return __LINE__; } while (0)
#define CLOSE(a, b, tol) CHECK(fabsl((long double)(a) - (b)) <= (tol))

int main(void) {
    int n;
    double i, s, c;
    CHECK(sqrt(9) == 3 && sqrtf(16) == 4 && sqrtl(25) == 5);
    CHECK(signbit(sqrt(-0.0)) && !signbit(fabs(-0.0)));
    CHECK(copysignf(4, -0.0f) == -4 && signbit(copysignl(0, -2)));
    CHECK(isnan(nan("")) && isnan(nanl("1")) && isnan(nanf("")));
    CHECK(fmin(NAN, 2) == 2 && fmax(-1, NAN) == -1 && fdim(-3, 1) == 0);
    CHECK(fmin(-0.0, 0) == 0 && fmax(0, -0.0) == 0);
    CHECK(frexp(-6, &n) == -0.75 && n == 3 && ldexp(-0.75, 3) == -6);
    CHECK(frexpl(LDBL_TRUE_MIN, &n) == 0.5L && n == -16444);
    CHECK(scalbnl(1, -16445) == LDBL_TRUE_MIN && scalblnf(1, -149) == FLT_TRUE_MIN);
    CHECK(isinf(scalbln(1, LONG_MAX)) && scalbln(1, LONG_MIN) == 0);
    CHECK(ilogb(DBL_TRUE_MIN) == -1074 && logbf(16) == 4);
    CHECK(nextafter(0, -1) == -DBL_TRUE_MIN && nextafterf(1, 2) == 1 + FLT_EPSILON);
    CHECK(nextafterl(INFINITY, 0) == LDBL_MAX && nextafterl(LDBL_TRUE_MIN, 0) == 0);
    CHECK(nexttoward(1, 1 + LDBL_EPSILON) == 1 + DBL_EPSILON);
    CHECK(floor(-0.25) == -1 && signbit(ceil(-0.25)) && truncf(1.9f) == 1);
    CHECK(round(-2.5) == -3 && nearbyint(2.5) == 2 && rint(3.5) == 4);
    CHECK(lrint(-2.5) == -2 && llroundl(2.5L) == 3 && signbit(roundl(-0.1L)));
    CHECK(modf(-3.25, &i) == -0.25 && i == -3);
    CHECK(signbit(modf(-INFINITY, &i)) && i == -INFINITY);
    CHECK(fmod(-7, 2) == -1 && remainder(-7, 2) == 1 && remainder(5, 2) == 1);
    CHECK(remquo(7, -2, &n) == -1 && n == -4);
    CHECK(fmodl(0x1p16000L, 3) == 1 && signbit(fmod(-8, 4)));

    CHECK(exp2(-1074) == DBL_TRUE_MIN && exp10(3) == 1000);
    CLOSE(expl(1), 2.71828182845904523536L, 1e-18L);
    CLOSE(log(10), M_LN10, 1e-15L);
    CHECK(log2l(LDBL_TRUE_MIN) == -16445 && log10(1000) == 3);
    CHECK(log1p(1e-20) == 1e-20 && expm1(-1e-20) == -1e-20);
    CHECK(pow(-2, 9) == -512 && pow(0, 0) == 1 && pow(1, NAN) == 1);
    CHECK(pow(-0.0, -3) == -INFINITY && !signbit(pow(-0.0, 2)));
    CLOSE(pow(2, 0.25), 1.18920711500272106672L, 1e-15L);
    CLOSE(powl(1 + LDBL_EPSILON, 0x1p74L) / 0xc.763a52d0570d414p+2951L, 1, 1e-18L);
    CLOSE(cbrt(-27), -3, 1e-15L);
    CLOSE(cbrtf(64), 4, 5e-7L);
    CHECK(hypot(3, 4) == 5);
    CLOSE(hypot(3e200, 4e200) / 1e200, 5, 1e-14L);

    sincos(M_PI / 6, &s, &c);
    CLOSE(s, 0.5, 2e-16L);
    CLOSE(c, 0.86602540378443864676L, 2e-16L);
    CLOSE(sin(1e300), -0.81788191211590859705L, 2e-16L);
    CLOSE(sinl(LDBL_MAX), 0.99215109912352649596L, 1e-18L);
    CLOSE(cosl(0x1p8000L), -0.99918451617653399684L, 1e-18L);
    CLOSE(tan(M_PI_4), 1, 2e-16L);
    CLOSE(acos(-1), M_PI, 1e-15L);
    CLOSE(asin(0.5), M_PI / 6, 1e-15L);
    CLOSE(atanf(1), M_PI_4, 1e-7L);
    CHECK(signbit(sin(-0.0)) && signbit(atan2(-0.0, 0.0)));
    CHECK(atan2(-0.0, -0.0) == -M_PI && atan2(INFINITY, INFINITY) == M_PI_4);
    CLOSE(asinh(sinh(-0.75)), -0.75, 1e-15L);
    CLOSE(acosh(cosh(2)), 2, 1e-15L);
    CLOSE(atanh(tanh(1)), 1, 1e-15L);
    CHECK(tanh(-INFINITY) == -1 && acosh(1) == 0 && isinf(atanh(1)));
    CHECK(isnan(pow(-3, 0.5)) && isnan(fmod(1, 0)) && isnan(sin(INFINITY)));
    CLOSE(erf(1), 0.84270079294971486934L, 1e-15L);
    CLOSE(erfc(5), 1.5374597944280348502e-12L, 2e-27L);
    CHECK(erfc(-INFINITY) == 2 && signbit(erf(-0.0)));
    CHECK(tgamma(6) == 120 && lgamma(1) == 0);
    CLOSE(tgamma(-0.5), -3.5449077018110320546L, 1e-14L);
    CLOSE(lgamma(-0.5), 1.2655121234846453965L, 1e-14L);
    CHECK(signgam == -1);
    CLOSE(lgammal(1 + LDBL_EPSILON) / LDBL_EPSILON, -0.57721566490153286061L, 1e-18L);
    CLOSE(lgammal(-LDBL_TRUE_MIN), -logl(LDBL_TRUE_MIN), 1e-14L);
    CHECK(fmaf(1 + FLT_EPSILON, 1 - FLT_EPSILON, -1) == -0x1p-46f);
    CHECK(fma(1 + DBL_EPSILON, 1 - DBL_EPSILON, -1) == -0x1p-104);
    CHECK(fmal(1 + LDBL_EPSILON, 1 - LDBL_EPSILON, -1) == -0x1p-126L);
    CHECK(fmal(LDBL_MAX, 2, -LDBL_MAX) == LDBL_MAX);
    CHECK(fma(DBL_TRUE_MIN, 0.5, DBL_TRUE_MIN) == 2 * DBL_TRUE_MIN);
    errno = 0;
    CHECK(isnan(sqrt(-1)) && errno == EDOM);
    errno = 0;
    CHECK(log(-0.0) == -INFINITY && errno == ERANGE);
    errno = 0;
    CHECK(isinf(exp(1000)) && errno == ERANGE);
    errno = 0;
    CHECK(pow(2, -5000) == 0 && errno == ERANGE);
    return 0;
}
