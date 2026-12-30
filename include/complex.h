#ifndef __HAYA_COMPLEX_H
#define __HAYA_COMPLEX_H

#define complex _Complex
#define _Complex_I (__builtin_complex(0.0f, 1.0f))
#undef I
#define I _Complex_I

/* Build each component separately to preserve signed zeros and infinities. */
#define CMPLXF(x, y) __builtin_complex((float)(x), (float)(y))
#define CMPLX(x, y)  __builtin_complex((double)(x), (double)(y))
#define CMPLXL(x, y) __builtin_complex((long double)(x), (long double)(y))

#define __HAYA_CX_UNARY(name) \
    float _Complex name##f(float _Complex); \
    double _Complex name(double _Complex); \
    long double _Complex name##l(long double _Complex)
#define __HAYA_CX_REAL(name) \
    float name##f(float _Complex); \
    double name(double _Complex); \
    long double name##l(long double _Complex)

__HAYA_CX_UNARY(cacos);
__HAYA_CX_UNARY(casin);
__HAYA_CX_UNARY(catan);
__HAYA_CX_UNARY(ccos);
__HAYA_CX_UNARY(csin);
__HAYA_CX_UNARY(ctan);
__HAYA_CX_UNARY(cacosh);
__HAYA_CX_UNARY(casinh);
__HAYA_CX_UNARY(catanh);
__HAYA_CX_UNARY(ccosh);
__HAYA_CX_UNARY(csinh);
__HAYA_CX_UNARY(ctanh);
__HAYA_CX_UNARY(cexp);
__HAYA_CX_UNARY(clog);

__HAYA_CX_REAL(cabs);
float _Complex cpowf(float _Complex, float _Complex);
double _Complex cpow(double _Complex, double _Complex);
long double _Complex cpowl(long double _Complex, long double _Complex);
__HAYA_CX_UNARY(csqrt);

__HAYA_CX_REAL(carg);
__HAYA_CX_REAL(cimag);
__HAYA_CX_UNARY(conj);
__HAYA_CX_UNARY(cproj);
__HAYA_CX_REAL(creal);

#undef __HAYA_CX_UNARY
#undef __HAYA_CX_REAL

/* Ordinary calls can avoid libm. Parenthesized names and function
   addresses still refer to the declarations above. */
#define crealf(z) __builtin_crealf((z))
#define creal(z)  __builtin_creal((z))
#define creall(z) __builtin_creall((z))
#define cimagf(z) __builtin_cimagf((z))
#define cimag(z)  __builtin_cimag((z))
#define cimagl(z) __builtin_cimagl((z))
#define conjf(z)  __builtin_conjf((z))
#define conj(z)   __builtin_conj((z))
#define conjl(z)  __builtin_conjl((z))

#endif
