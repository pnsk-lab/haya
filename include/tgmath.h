#ifndef __HAYA_TGMATH_H
#define __HAYA_TGMATH_H

#include <math.h>

#ifndef __STDC_NO_COMPLEX__
#include <complex.h>

/* The controlling expression only determines precision and domain.
   Name both families explicitly for the fabs/cabs pair. */
#define __HAYA_TG_BOTH(fn, cx, x) \
    _Generic(+(x), float: fn##f, long double: fn##l, \
             float _Complex: cx##f, double _Complex: cx, \
             long double _Complex: cx##l, default: fn)

/* Integer generic arguments count as double before combining operand
   types. In particular, pow(1.0f, 2) calls the double function. */
#define __HAYA_TG_ARG(x) \
    _Generic(+(x), float: 0.0f, long double: 0.0L, \
             float _Complex: (float _Complex)0, \
             double _Complex: (double _Complex)0, \
             long double _Complex: (long double _Complex)0, default: 0.0)

#define carg(z) __HAYA_TG_BOTH(carg, carg, (z))((z))
#define cproj(z) __HAYA_TG_BOTH(cproj, cproj, (z))((z))

/* Use the type of a zero-valued expression to select complex precision.
   The cast then promotes real arguments once without a library call.
   Both Haya and GCC implement ~ on complex values as conjugation. */
#undef creal
#undef cimag
#undef conj
#define __HAYA_TG_COMPLEX(z) ((__typeof__(__HAYA_TG_ARG(z) + (float _Complex)0))(z))
#define creal(z) (__real__ __HAYA_TG_COMPLEX(z))
#define cimag(z) (__imag__ __HAYA_TG_COMPLEX(z))
#define conj(z) (__extension__ (~__HAYA_TG_COMPLEX(z)))
#else
#define __HAYA_TG_BOTH(fn, cx, x) __HAYA_TG_SELECT(fn, (x))
#define __HAYA_TG_ARG(x) _Generic(+(x), float: 0.0f, long double: 0.0L, default: 0.0)
#endif

/* The real families require a real generic argument. Integer exponents
   and output pointers have fixed types and do not affect selection. */
#define __HAYA_TG_PICK(name, x) \
    _Generic((x), float: name##f, double: name, long double: name##l)
#define __HAYA_TG_SELECT(name, x) __HAYA_TG_PICK(name, __HAYA_TG_ARG(x))
#define __HAYA_TG_PAIR(name, x, y) \
    __HAYA_TG_PICK(name, __HAYA_TG_ARG(x) + __HAYA_TG_ARG(y))

#define acos(x) __HAYA_TG_BOTH(acos, cacos, (x))((x))
#define asin(x) __HAYA_TG_BOTH(asin, casin, (x))((x))
#define atan(x) __HAYA_TG_BOTH(atan, catan, (x))((x))
#define atan2(x, y) __HAYA_TG_PAIR(atan2, (x), (y))((x), (y))
#define cos(x) __HAYA_TG_BOTH(cos, ccos, (x))((x))
#define sin(x) __HAYA_TG_BOTH(sin, csin, (x))((x))
#define tan(x) __HAYA_TG_BOTH(tan, ctan, (x))((x))
#define acosh(x) __HAYA_TG_BOTH(acosh, cacosh, (x))((x))
#define asinh(x) __HAYA_TG_BOTH(asinh, casinh, (x))((x))
#define atanh(x) __HAYA_TG_BOTH(atanh, catanh, (x))((x))
#define cosh(x) __HAYA_TG_BOTH(cosh, ccosh, (x))((x))
#define sinh(x) __HAYA_TG_BOTH(sinh, csinh, (x))((x))
#define tanh(x) __HAYA_TG_BOTH(tanh, ctanh, (x))((x))

#define exp(x) __HAYA_TG_BOTH(exp, cexp, (x))((x))
#define exp2(x) __HAYA_TG_SELECT(exp2, (x))((x))
#define expm1(x) __HAYA_TG_SELECT(expm1, (x))((x))
#define frexp(x, p) __HAYA_TG_SELECT(frexp, (x))((x), (p))
#define ilogb(x) __HAYA_TG_SELECT(ilogb, (x))((x))
#define ldexp(x, n) __HAYA_TG_SELECT(ldexp, (x))((x), (n))
#define log(x) __HAYA_TG_BOTH(log, clog, (x))((x))
#define log10(x) __HAYA_TG_SELECT(log10, (x))((x))
#define log1p(x) __HAYA_TG_SELECT(log1p, (x))((x))
#define log2(x) __HAYA_TG_SELECT(log2, (x))((x))
#define logb(x) __HAYA_TG_SELECT(logb, (x))((x))
#define scalbn(x, n) __HAYA_TG_SELECT(scalbn, (x))((x), (n))
#define scalbln(x, n) __HAYA_TG_SELECT(scalbln, (x))((x), (n))

#define cbrt(x) __HAYA_TG_SELECT(cbrt, (x))((x))
#define fabs(x) __HAYA_TG_BOTH(fabs, cabs, (x))((x))
#define hypot(x, y) __HAYA_TG_PAIR(hypot, (x), (y))((x), (y))
#define pow(x, y) __HAYA_TG_BOTH(pow, cpow, __HAYA_TG_ARG(x) + __HAYA_TG_ARG(y))((x), (y))
#define sqrt(x) __HAYA_TG_BOTH(sqrt, csqrt, (x))((x))
#define erf(x) __HAYA_TG_SELECT(erf, (x))((x))
#define erfc(x) __HAYA_TG_SELECT(erfc, (x))((x))
#define lgamma(x) __HAYA_TG_SELECT(lgamma, (x))((x))
#define tgamma(x) __HAYA_TG_SELECT(tgamma, (x))((x))

#define ceil(x) __HAYA_TG_SELECT(ceil, (x))((x))
#define floor(x) __HAYA_TG_SELECT(floor, (x))((x))
#define nearbyint(x) __HAYA_TG_SELECT(nearbyint, (x))((x))
#define rint(x) __HAYA_TG_SELECT(rint, (x))((x))
#define lrint(x) __HAYA_TG_SELECT(lrint, (x))((x))
#define llrint(x) __HAYA_TG_SELECT(llrint, (x))((x))
#define round(x) __HAYA_TG_SELECT(round, (x))((x))
#define lround(x) __HAYA_TG_SELECT(lround, (x))((x))
#define llround(x) __HAYA_TG_SELECT(llround, (x))((x))
#define trunc(x) __HAYA_TG_SELECT(trunc, (x))((x))

#define fmod(x, y) __HAYA_TG_PAIR(fmod, (x), (y))((x), (y))
#define remainder(x, y) __HAYA_TG_PAIR(remainder, (x), (y))((x), (y))
#define remquo(x, y, p) __HAYA_TG_PAIR(remquo, (x), (y))((x), (y), (p))
#define copysign(x, y) __HAYA_TG_PAIR(copysign, (x), (y))((x), (y))
#define nextafter(x, y) __HAYA_TG_PAIR(nextafter, (x), (y))((x), (y))
#define nexttoward(x, y) __HAYA_TG_SELECT(nexttoward, (x))((x), (y))
#define fdim(x, y) __HAYA_TG_PAIR(fdim, (x), (y))((x), (y))
#define fmax(x, y) __HAYA_TG_PAIR(fmax, (x), (y))((x), (y))
#define fmin(x, y) __HAYA_TG_PAIR(fmin, (x), (y))((x), (y))
#define fma(x, y, z) __HAYA_TG_PICK(fma, \
    __HAYA_TG_ARG(x) + __HAYA_TG_ARG(y) + __HAYA_TG_ARG(z))((x), (y), (z))

#endif
