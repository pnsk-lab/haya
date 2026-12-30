#include <complex.h>
#include <float.h>
#include <math.h>

#define CHECK(test) do { if (!(test)) return __LINE__; } while (0)
#define NEAR(a, b, tol) CHECK(fabsl((a) - (b)) <= (tol))

static int near_z(double complex z, double x, double y) {
    return fabs(creal(z) - x) < 2e-14 && fabs(cimag(z) - y) < 2e-14;
}

int main(void) {
    double complex z = CMPLX(3, 4);
    CHECK((creal)(z) == 3 && (cimag)(z) == 4);
    CHECK(near_z((conj)(z), 3, -4));
    CHECK(cabs(z) == 5 && carg(z) == atan2(4, 3));
    CHECK(near_z(cproj(z), 3, 4));
    z = cproj(CMPLX(-INFINITY, -2));
    CHECK(creal(z) == INFINITY && !cimag(z) && signbit(cimag(z)));
    z = cproj(CMPLX(NAN, INFINITY));
    CHECK(creal(z) == INFINITY && !cimag(z));
    CHECK(near_z(csqrt(CMPLX(3, -4)), 2, -1));
    CHECK(near_z(csqrt(CMPLX(-4, 0)), 0, 2));
    CHECK(near_z(csqrt(CMPLX(-4, -0.0)), 0, -2));
    z = csqrt(CMPLX(-0.0, -0.0));
    CHECK(!signbit(creal(z)) && signbit(cimag(z)));
    CHECK(near_z(clog(CMPLX(-1, 0)), 0, M_PI));
    CHECK(near_z(clog(CMPLX(-1, -0.0)), 0, -M_PI));
    CHECK(near_z(cexp(CMPLX(0, M_PI)), -1, 0));
    CHECK(near_z(cpow(CMPLX(3, 4), CMPLX(2, 0)), -7, 24));
    CHECK(near_z(cpow(CMPLX(-4, -0.0), CMPLX(0.5, 0)), 0, -2));
    CHECK(near_z(cpow(CMPLX(0, 1), CMPLX(6, 0)), -1, 0));
    CHECK(near_z(cpow(CMPLX(0, 1), CMPLX(0, 1)), exp(-M_PI_2), 0));

    z = CMPLX(-0.75, 1.25);
    CHECK(near_z(cexp(clog(z)), -0.75, 1.25));
    CHECK(near_z(csin(casin(z)), -0.75, 1.25));
    CHECK(near_z(ccos(cacos(z)), -0.75, 1.25));
    CHECK(near_z(ctan(catan(z)), -0.75, 1.25));
    CHECK(near_z(csinh(casinh(z)), -0.75, 1.25));
    CHECK(near_z(ccosh(cacosh(z)), -0.75, 1.25));
    CHECK(near_z(ctanh(catanh(z)), -0.75, 1.25));
    CHECK(near_z(casin(CMPLX(2, 0)), M_PI_2, acosh(2)));
    CHECK(near_z(cacos(CMPLX(2, -0.0)), 0, acosh(2)));
    CHECK(near_z(cacosh(CMPLX(-2, -0.0)), acosh(2), -M_PI));
    CHECK(near_z(catanh(CMPLX(-2, -0.0)), -atanh(0.5), -M_PI_2));
    z = catanh(CMPLX(1, -0.0));
    CHECK(creal(z) == INFINITY && signbit(cimag(z)));
    CHECK(near_z(catan(CMPLX(-0.0, INFINITY)), -M_PI_2, 0));
    CHECK(near_z(ctanh(CMPLX(1000, 0.5)), 1, 0));
    z = cexp(CMPLX(1000, 1e-300));
    CHECK(isinf(creal(z)) && isfinite(cimag(z)) && cimag(z) > 1e130);

    float complex f = CMPLXF(-3, 4);
    CHECK((crealf)(f) == -3 && (cimagf)((conjf)(f)) == -4 && cabsf(f) == 5);
    f = csqrtf(f);
    CHECK(crealf(f) == 1 && cimagf(f) == 2);
    f = cpowf(f, CMPLXF(2, 0));
    NEAR(crealf(f), -3, 1e-6f);
    NEAR(cimagf(f), 4, 1e-6f);
    long double complex w = csqrtl(CMPLXL(LDBL_MAX, LDBL_MAX));
    CHECK(isfinite((creall)(w)) && isfinite((cimagl)(w)));
    NEAR(cimagl(w) / creall(w), sqrtl(2) - 1, 1e-18L);
    w = clogl(CMPLXL(1, 0x1p-40L));
    NEAR(creall(w), 0x1p-81L, 1e-41L);
    w = casinl(CMPLXL(1, 1e-4000L));
    NEAR(cimagl(w) / 1e-2000L, 1, 1e-18L);
    w = catanhl(CMPLXL(1, 1e-4000L));
    CHECK(isfinite(creall(w)) && creall(w) > 4500);
    NEAR(cimagl(w), 0.78539816339744830962L, 1e-18L);
    return 0;
}
