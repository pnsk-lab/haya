#ifndef __HAYA_MATH_H
#define __HAYA_MATH_H

typedef float float_t;
typedef double double_t;

#define HUGE_VAL __builtin_inf()
#define HUGE_VALF __builtin_inff()
#define HUGE_VALL __builtin_infl()
#define INFINITY __builtin_inff()
#define NAN __builtin_nanf("")

#define FP_NAN 0
#define FP_INFINITE 1
#define FP_ZERO 2
#define FP_SUBNORMAL 3
#define FP_NORMAL 4
#define FP_ILOGB0 (-2147483647 - 1)
#define FP_ILOGBNAN (-2147483647 - 1)
#define MATH_ERRNO 1
#define MATH_ERREXCEPT 2
#define math_errhandling (MATH_ERRNO | MATH_ERREXCEPT)

#define fpclassify(x) __builtin_fpclassify(FP_NAN, FP_INFINITE, FP_NORMAL, \
                                           FP_SUBNORMAL, FP_ZERO, (x))
#define isnan(x) __builtin_isnan((x))
#define isinf(x) __builtin_isinf((x))
#define isfinite(x) __builtin_isfinite((x))
#define isnormal(x) __builtin_isnormal((x))
#define signbit(x) __builtin_signbit((x))

#define isgreater(x, y) __builtin_isgreater((x), (y))
#define isgreaterequal(x, y) __builtin_isgreaterequal((x), (y))
#define isless(x, y) __builtin_isless((x), (y))
#define islessequal(x, y) __builtin_islessequal((x), (y))
#define islessgreater(x, y) __builtin_islessgreater((x), (y))
#define isunordered(x, y) __builtin_isunordered((x), (y))

/* For the uniform families the function name selects argument precision. */
#define __HAYA_UNARY(name) \
    double name(double); float name##f(float); long double name##l(long double)
#define __HAYA_BINARY(name) \
    double name(double, double); float name##f(float, float); \
    long double name##l(long double, long double)
#define __HAYA_RET(type, name) \
    type name(double); type name##f(float); type name##l(long double)
#define __HAYA_EXTRA(name, type) \
    double name(double, type); float name##f(float, type); long double name##l(long double, type)

__HAYA_UNARY(acos);
__HAYA_UNARY(asin);
__HAYA_UNARY(atan);
__HAYA_BINARY(atan2);
__HAYA_UNARY(cos);
__HAYA_UNARY(sin);
__HAYA_UNARY(tan);
__HAYA_UNARY(acosh);
__HAYA_UNARY(asinh);
__HAYA_UNARY(atanh);
__HAYA_UNARY(cosh);
__HAYA_UNARY(sinh);
__HAYA_UNARY(tanh);

__HAYA_UNARY(exp);
__HAYA_UNARY(exp2);
__HAYA_UNARY(expm1);
__HAYA_EXTRA(frexp, int *);
__HAYA_RET(int, ilogb);
__HAYA_EXTRA(ldexp, int);
__HAYA_UNARY(log);
__HAYA_UNARY(log10);
__HAYA_UNARY(log1p);
__HAYA_UNARY(log2);
__HAYA_UNARY(logb);
double modf(double, double *);
float modff(float, float *);
long double modfl(long double, long double *);
__HAYA_EXTRA(scalbn, int);
__HAYA_EXTRA(scalbln, long);

__HAYA_UNARY(cbrt);
__HAYA_UNARY(fabs);
__HAYA_BINARY(hypot);
__HAYA_BINARY(pow);
__HAYA_UNARY(sqrt);
__HAYA_UNARY(erf);
__HAYA_UNARY(erfc);
__HAYA_UNARY(lgamma);
__HAYA_UNARY(tgamma);

__HAYA_UNARY(ceil);
__HAYA_UNARY(floor);
__HAYA_UNARY(nearbyint);
__HAYA_UNARY(rint);
__HAYA_RET(long, lrint);
__HAYA_RET(long long, llrint);
__HAYA_UNARY(round);
__HAYA_RET(long, lround);
__HAYA_RET(long long, llround);
__HAYA_UNARY(trunc);

__HAYA_BINARY(fmod);
__HAYA_BINARY(remainder);
double remquo(double, double, int *);
float remquof(float, float, int *);
long double remquol(long double, long double, int *);
__HAYA_BINARY(copysign);
double nan(const char *);
float nanf(const char *);
long double nanl(const char *);
__HAYA_BINARY(nextafter);
__HAYA_EXTRA(nexttoward, long double);
__HAYA_BINARY(fdim);
__HAYA_BINARY(fmax);
__HAYA_BINARY(fmin);
double fma(double, double, double);
float fmaf(float, float, float);
long double fmal(long double, long double, long double);

/* POSIX and GNU extensions. */
extern int signgam;
__HAYA_UNARY(exp10);
__HAYA_UNARY(j0);
__HAYA_UNARY(j1);
__HAYA_UNARY(y0);
__HAYA_UNARY(y1);
double jn(int, double);
float jnf(int, float);
long double jnl(int, long double);
double yn(int, double);
float ynf(int, float);
long double ynl(int, long double);
void sincos(double, double *, double *);
void sincosf(float, float *, float *);
void sincosl(long double, long double *, long double *);

#undef __HAYA_UNARY
#undef __HAYA_BINARY
#undef __HAYA_RET
#undef __HAYA_EXTRA

#define M_E 2.71828182845904523536
#define M_LOG2E 1.44269504088896340736
#define M_LOG10E 0.43429448190325182765
#define M_LN2 0.69314718055994530942
#define M_LN10 2.30258509299404568402
#define M_PI 3.14159265358979323846
#define M_PI_2 1.57079632679489661923
#define M_PI_4 0.78539816339744830962
#define M_1_PI 0.31830988618379067154
#define M_2_PI 0.63661977236758134308
#define M_2_SQRTPI 1.12837916709551257390
#define M_SQRT2 1.41421356237309504880
#define M_SQRT1_2 0.70710678118654752440

#endif
