/*
 * Standalone real math for Haya on x86-64.
 *
 * Most functions share an x87 extended-precision kernel. Series terminate
 * below extended precision on their reduced intervals. Results are intended
 * for round-to-nearest. Correct rounding is not guaranteed. Domain errors
 * and poles set errno. Floating point exception flags are not emulated.
 */
#include <errno.h>
#include <float.h>
#include <fenv.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>

typedef long double Real;
typedef union { float x; uint32_t bits; } Binary32;
typedef union { double x; uint64_t bits; } Binary64;
typedef union {
    Real x;
    struct { uint64_t mant; uint16_t se; } rep;
} Extended;

/* A result can be representable in extended precision and still overflow
 * or underflow when returned in the caller's format. */
static float narrow32(Real x) {
    float result = (float)x;
    if (isfinite(x) && (isinf(result) || (!result && x))) errno = ERANGE;
    return result;
}

static double narrow64(Real x) {
    double result = (double)x;
    if (isfinite(x) && (isinf(result) || (!result && x))) errno = ERANGE;
    return result;
}

#define UNARY(name) \
    float name##f(float x) { return narrow32(name##l(x)); } \
    double name(double x) { return narrow64(name##l(x)); }
#define BINARY(name) \
    float name##f(float x, float y) { return narrow32(name##l(x, y)); } \
    double name(double x, double y) { return narrow64(name##l(x, y)); }
#define EXTRA(name, type) \
    float name##f(float x, type n) { return narrow32(name##l(x, n)); } \
    double name(double x, type n) { return narrow64(name##l(x, n)); }

static Real domain(void) {
    errno = EDOM;
    return NAN;
}

static Real range(Real result) {
    errno = ERANGE;
    return result;
}

float fabsf(float x) { return __builtin_fabsf(x); }
double fabs(double x) { return __builtin_fabs(x); }
Real fabsl(Real x) { return __builtin_fabsl(x); }

float sqrtf(float x) { return x < 0 ? domain() : __builtin_sqrtf(x); }
double sqrt(double x) { return x < 0 ? domain() : __builtin_sqrt(x); }
Real sqrtl(Real x) { return x < 0 ? domain() : __builtin_sqrtl(x); }

/* The optional implementation-defined NaN tag is ignored. */
float nanf(const char *tag) { (void)tag; return NAN; }
double nan(const char *tag) { (void)tag; return NAN; }
Real nanl(const char *tag) { (void)tag; return NAN; }

Real copysignl(Real x, Real y) {
    Extended a = {x}, b = {y};
    a.rep.se = (a.rep.se & 0x7fff) | (b.rep.se & 0x8000);
    return a.x;
}
BINARY(copysign)

Real fmaxl(Real x, Real y) {
    if (isnan(y)) return x;
    if (x == y) return signbit(x) ? y : x;
    return x > y ? x : y;
}
BINARY(fmax)

Real fminl(Real x, Real y) {
    if (isnan(y)) return x;
    if (x == y) return signbit(x) ? x : y;
    return x < y ? x : y;
}
BINARY(fmin)

Real fdiml(Real x, Real y) {
    Real r = x <= y ? 0 : x - y;
    if (isinf(r) && isfinite(x) && isfinite(y)) return range(r);
    return r;
}
BINARY(fdim)

Real frexpl(Real x, int *exponent) {
    if (!x || !isfinite(x)) {
        *exponent = 0;
        return x;
    }
    Extended a = {x};
    int shift = 0;
    if (!(a.rep.se & 0x7fff)) {
        a.x = x * 0x1p64L;
        shift = 64;
    }
    *exponent = (a.rep.se & 0x7fff) - 16382 - shift;
    a.rep.se = (a.rep.se & 0x8000) | 16382;
    return a.x;
}
EXTRA(frexp, int *)

Real scalblnl(Real x, long n) {
    if (!x || !isfinite(x)) return x;
    int exp;
    Extended a = {frexpl(x, &exp)};
    if (n > 16384 - exp) return range(copysignl(HUGE_VALL, x));
    if (n < -16445 - exp) return range(copysignl(0, x));
    exp += n + 16382;
    /* A final hardware multiplication rounds subnormals just once. */
    a.rep.se = (a.rep.se & 0x8000) | (exp > 0 ? exp : exp + 64);
    if (exp > 0) return a.x;
    Real subnormal = a.x * 0x1p-64L;
    return subnormal ? subnormal : range(subnormal);
}
EXTRA(scalbln, long)
Real scalbnl(Real x, int n) { return scalblnl(x, n); }
EXTRA(scalbn, int)
Real ldexpl(Real x, int n) { return scalblnl(x, n); }
EXTRA(ldexp, int)

int ilogbl(Real x) {
    int exp;
    if (!x || !isfinite(x)) {
        errno = EDOM;
        return !x ? FP_ILOGB0 : isnan(x) ? FP_ILOGBNAN : INT_MAX;
    }
    frexpl(x, &exp);
    return exp - 1;
}
int ilogb(double x) { return ilogbl(x); }
int ilogbf(float x) { return ilogbl(x); }

Real logbl(Real x) {
    if (!x) return range(-HUGE_VALL);
    return isfinite(x) ? ilogbl(x) : fabsl(x);
}
UNARY(logb)

#define STEP(name, T, U, minimum) \
    T name(T x, Real y) { \
        if (isnan(x) || isnan(y)) return x + y; \
        if (x == y) return y; \
        if (!x) return copysignl(minimum, y); \
        U a = {x}; \
        if ((x > 0) == (y > x)) a.bits++; \
        else a.bits--; \
        if (isinf(a.x) || !a.x) errno = ERANGE; \
        return a.x; \
    }
STEP(nexttowardf, float, Binary32, FLT_TRUE_MIN)
STEP(nexttoward, double, Binary64, DBL_TRUE_MIN)
float nextafterf(float x, float y) { return nexttowardf(x, y); }
double nextafter(double x, double y) { return nexttoward(x, y); }

Real nextafterl(Real x, Real y) {
    if (isnan(x) || isnan(y)) return x + y;
    if (x == y) return y;
    if (!x) return copysignl(LDBL_TRUE_MIN, y);
    /* Unlike binary32/64, the integer bit is explicit in x87 numbers. */
    Extended a = {x};
    uint64_t top = 1UL << 63;
    if ((x > 0) == (y > x)) {
        if (++a.rep.mant == 0) a.rep.mant = top;
        if (a.rep.mant == top) a.rep.se++;
    } else {
        if (a.rep.mant == top && (--a.rep.se & 0x7fff)) a.rep.mant = 0;
        a.rep.mant--;
    }
    if (isinf(a.x) || !a.x) errno = ERANGE;
    return a.x;
}
Real nexttowardl(Real x, Real y) { return nextafterl(x, y); }

Real truncl(Real x) {
    if (!(fabsl(x) < 0x1p63L)) return x;
    return copysignl((long)x, x);
}
UNARY(trunc)

Real floorl(Real x) {
    Real i = truncl(x);
    return x < i ? i - 1 : i;
}
UNARY(floor)

Real ceill(Real x) {
    Real i = truncl(x);
    return x > i ? i + 1 : i;
}
UNARY(ceil)

Real roundl(Real x) {
    if (!isfinite(x)) return x;
    Real i = truncl(x);
    return fabsl(x - i) >= 0.5L ? i + copysignl(1, x) : i;
}
UNARY(round)

Real rintl(Real x) {
    if (!(fabsl(x) < 0x1p63L)) return x;
    Real shift = copysignl(0x1p63L, x);
    return copysignl((x + shift) - shift, x);
}
UNARY(rint)
/* Discard fractional bits without executing an inexact operation. This
 * also preserves a preexisting FE_INEXACT and works when traps are enabled. */
Real nearbyintl(Real x) {
    Extended a = {x};
    int e = (a.rep.se & 0x7fff) - 16383;
    if (e >= 63 || !a.rep.mant) return e == 16384 ? x + x : x;
    int mode = fegetround();
    int away = mode == ((a.rep.se >> 15) ? FE_DOWNWARD : FE_UPWARD);
    uint64_t top = 1UL << 63;
    if (e < 0) {
        if (mode == FE_TONEAREST) away = e == -1 && a.rep.mant > top;
        return copysignl(away, x);
    }
    uint64_t unit = top >> e;
    uint64_t tail = a.rep.mant & (unit - 1);
    if (!tail) return x;
    a.rep.mant -= tail;
    if (mode == FE_TONEAREST)
        away = tail > unit / 2 || (tail == unit / 2 && (a.rep.mant & unit));
    if (away && !(a.rep.mant += unit)) {
        a.rep.mant = top;
        a.rep.se++;
    }
    return a.x;
}
UNARY(nearbyint)

#define INT_ROUND(type, name, op) \
    type name##l(Real x) { \
        Real i = op(x); \
        if (!(i >= -0x1p63L && i < 0x1p63L)) { errno = EDOM; return LONG_MIN; } \
        return (type)i; \
    } \
    type name(double x) { return name##l(x); } \
    type name##f(float x) { return name##l(x); }
INT_ROUND(long, lrint, rintl)
INT_ROUND(long long, llrint, rintl)
INT_ROUND(long, lround, roundl)
INT_ROUND(long long, llround, roundl)

#define MODF(name, T) \
    T name(T x, T *iptr) { \
        *iptr = truncl(x); \
        return copysignl(isinf(x) ? 0 : x - *iptr, x); \
    }
MODF(modff, float)
MODF(modf, double)
MODF(modfl, Real)

/* Binary division on normalized fractions keeps each subtraction exact.
 * The nearest-remainder functions only need the quotient's low bits. */
static Real divide(Real x, Real y, int *quo) {
    if (quo) *quo = 0;
    if (isnan(x) || isnan(y)) return x + y;
    if (isinf(x) || !y) return domain();
    if (!x || isinf(y)) return x;
    int ex, ey, q = 0;
    Real r = fabsl(x), d = fabsl(y);
    if (r >= d) {
        Real a = frexpl(r, &ex), b = frexpl(d, &ey);
        for (int i = ex - ey; i >= 0; --i) {
            int bit = a >= b;
            if (bit) a -= b;
            q = (2 * q + bit) & 127;
            if (!a) {
                q = i >= 7 ? 0 : (q << i) & 127;
                break;
            }
            if (i) a *= 2;
        }
        r = scalbnl(a, ey);
    }
    if (quo) {
        if (r > d - r || (r == d - r && (q & 1))) {
            r -= d;
            q = (q + 1) & 127;
        }
        *quo = (x < 0) == (y < 0) ? q : -q;
    }
    return x < 0 ? -r : r;
}

Real fmodl(Real x, Real y) { return divide(x, y, 0); }
BINARY(fmod)
Real remainderl(Real x, Real y) { int q; return divide(x, y, &q); }
BINARY(remainder)
Real remquol(Real x, Real y, int *q) { return divide(x, y, q); }
float remquof(float x, float y, int *q) { return remquol(x, y, q); }
double remquo(double x, double y, int *q) { return remquol(x, y, q); }

static const Real ln2 = 0.693147180559945309417232121458176568L;
static const Real ln10 = 2.30258509299404568401799145468436421L;
static const Real pi = 3.14159265358979323846264338327950288L;

/* Horner evaluation of exp(x) - 1 for |x| <= 1/2. */
static Real exp_delta(Real x) {
    Real p = 1;
    for (int k = 20; k >= 2; --k) p = 1 + x * p / k;
    return x * p;
}

Real expl(Real x) {
    if (isnan(x)) return x;
    if (isinf(x)) return x < 0 ? 0 : x;
    if (x > 11400) return range(HUGE_VALL);
    if (x < -11400) return range(0);
    int n = (int)rintl(x / ln2);
    /* The high part of ln(2) has 40 bits, so its product with n is exact. */
    Real r = (x - n * 0xb17217f7d1p-40L) - n * 7.37100256516779890183404013e-13L;
    return scalbnl(1 + exp_delta(r), n);
}
UNARY(exp)

Real exp2l(Real x) {
    if (isnan(x)) return x;
    if (isinf(x)) return x < 0 ? 0 : x;
    if (x >= 16384) return range(HUGE_VALL);
    if (x < -16446) return range(0);
    int n = (int)rintl(x);
    return scalbnl(1 + exp_delta((x - n) * ln2), n);
}
UNARY(exp2)

Real expm1l(Real x) {
    if (x < -50) return -1;
    return fabsl(x) < 0.5L ? exp_delta(x) : expl(x) - 1;
}
UNARY(expm1)

Real exp10l(Real x) { return powl(10, x); }
UNARY(exp10)

/* For |t| <= 0.2 the odd series for atanh(t) and atan(t) differ only
 * in the sign of the squared argument. */
static Real odd_series(Real t, Real square) {
    Real p = 0;
    for (int k = 31; k >= 1; k -= 2) p = 1.0L / k + square * p;
    return t * p;
}

static Real log_fraction(Real x) {
    Real t = x / (2 + x);
    return 2 * odd_series(t, t * t);
}

/* Factor x = 2^e m with 1/sqrt(2) <= m < sqrt(2). */
static Real log_mantissa(Real x, int *e) {
    Real m = frexpl(x, e);
    if (m < 0.707106781186547524400844362105L) {
        m *= 2;
        --*e;
    }
    return m;
}

static Real logarithm(Real x, int base2) {
    if (!x) return range(-HUGE_VALL);
    if (x < 0) return domain();
    if (!isfinite(x)) return x;
    int e;
    Real m = log_mantissa(x, &e);
    Real fraction = log_fraction(m - 1);
    return base2 ? e + fraction / ln2 : e * ln2 + fraction;
}
Real logl(Real x) { return logarithm(x, 0); }
UNARY(log)
Real log2l(Real x) { return logarithm(x, 1); }
UNARY(log2)
Real log10l(Real x) { return logl(x) / ln10; }
UNARY(log10)
Real log1pl(Real x) {
    if (fabsl(x) < 0x1p-64L) return x;
    return fabsl(x) <= 0.25L ? log_fraction(x) : logl(1 + x);
}
UNARY(log1p)

/* A plain y * log2(x) can lose 14 significant bits when it is reduced
 * modulo one. Keep low parts of the logarithm and product until after
 * reduction. Only the first four odd-series terms need compensation. */
static Real power(Real x, Real y) {
    int e;
    Real m = log_mantissa(x, &e);
    Real u = (m - 1) / 2, v = 1 + u;
    Real t = u / v;
    Real dt = (fmal(-t, v, u) - t * (u - (v - 1))) / v;
    Real z = t * t, dz = fmal(t, t, -z) + 2 * t * dt;
    Real p = 0, dp = 0;
    /* lcm(1,3,...,31) makes all coefficients exact integers. */
    const Real common = 4512611027925.0L;
    for (int k = 31; k > 0; k -= 2) {
        Real c = common / k, product = p * z;
        Real sum = c + product;
        if (k <= 7)
            dp = (c - sum + product) + fmal(p, z, -product) + p * dz + z * dp;
        p = sum;
    }
    Real a = p * t, da = fmal(p, t, -a) + p * dt + t * dp;
    Real b = a / common, db = (fmal(-b, common, a) + da) / common;
    Real fraction = 2 * b / ln2;
    const Real dl = -1.145835272679873281093529986196612e-20L;
    Real df = (fmal(-fraction, ln2, 2 * b) + 2 * db - fraction * dl) / ln2;
    Real logx = e + fraction, dlog = (e - logx + fraction) + df;
    Real n = y * logx;
    if (n > 16384) return range(HUGE_VALL);
    if (n < -16446) return range(0);
    int rounded = (int)rintl(n);
    Real residual = (n - rounded) + (fmal(y, logx, -n) + y * dlog);
    return scalbnl(1 + exp_delta(residual * ln2), rounded);
}

Real powl(Real x, Real y) {
    if (!y || x == 1) return 1;
    if (isnan(x) || isnan(y)) return x + y;
    Real a = fabsl(x), b = fabsl(y);
    if (isinf(y)) {
        if (a == 1) return 1;
        return (a > 1) == (y > 0) ? HUGE_VALL : 0;
    }
    int integer = truncl(b) == b;
    int odd = integer && b < 0x1p64L && ((uint64_t)b & 1);
    int negative = signbit(x) && odd;
    Real result;
    if (!a) result = y < 0 ? range(HUGE_VALL) : 0;
    else if (isinf(a)) result = y < 0 ? 0 : HUGE_VALL;
    else if (x < 0 && !integer) return domain();
    else if (y == 0.5L) result = sqrtl(a);
    else if (integer && (b <= 8 || (y > 0 && y < 256 && truncl(a) == a))) {
        if (y < 0) a = 1 / a;
        result = 1;
        for (unsigned n = (unsigned)b; n; n >>= 1) {
            if (n & 1) result *= a;
            if (n > 1) a *= a;
        }
        if (!result || isinf(result)) errno = ERANGE;
    } else result = power(a, y);
    return negative ? -result : result;
}
BINARY(pow)

Real cbrtl(Real x) {
    if (!x || !isfinite(x)) return x;
    int e;
    Real m = frexpl(fabsl(x), &e);
    int scale = e >= 0 ? e / 3 : (e - 2) / 3;
    m *= 1 << (e - 3 * scale);
    /* m is in [1/2,4), so Newton's iteration has a fixed cost. */
    Real r = 1;
    for (int i = 0; i < 8; ++i) r = (2 * r + m / (r * r)) / 3;
    return copysignl(scalbnl(r, scale), x);
}
UNARY(cbrt)

Real hypotl(Real x, Real y) {
    if (isinf(x) || isinf(y)) return HUGE_VALL;
    if (isnan(x) || isnan(y)) return x + y;
    Real a = fabsl(x), b = fabsl(y);
    if (b > a) { Real t = a; a = b; b = t; }
    if (!b) return a;
    Real r = b / a;
    Real h = a * sqrtl(1 + r * r);
    return isinf(h) ? range(h) : h;
}
BINARY(hypot)

#include "reduction.h"

static uint32_t extract(const uint32_t *p, int i, int shift) {
    return (((uint64_t)p[i + 1] << 32) | p[i]) >> shift;
}

/* Keep only the low two integer bits and the fraction of x * 2/pi.
 * Writing x = mant * 2^(e-64), the binary point in the integer product
 * lies 16768 + 64 - e bits from its right end. Nine words below it leave
 * two full guard words for carries from the omitted digits of 2/pi.
 * Cost is independent of the input exponent, even up to LDBL_MAX. */
static int reduce_large(Real x, Real *reduced) {
    int e;
    Extended m = {frexpl(x, &e)};
    int point = 16768 + 64 - e;
    int first = point / 32 - 9, shift = point % 32;
    uint32_t p[12] = {0};
    for (int i = 0; i < 2; ++i) {
        uint64_t limb = (uint32_t)(m.rep.mant >> (32 * i));
        uint64_t carry = 0;
        for (int j = 0; j < 11; ++j) {
            int k = first + j;
            uint64_t digit = k < 524 ? two_over_pi[k] : 0;
            uint64_t sum = limb * digit + p[i + j] + carry;
            p[i + j] = sum;
            carry = sum >> 32;
        }
    }
    int quadrant = extract(p, 9, shift) & 3;
    int up = extract(p, 8, shift) >> 31;
    /* Complement before converting to retain precision near multiples
     * of pi/2. The final two's-complement +1 is below our guard bits. */
    Real fraction = 0;
    for (int i = 2; i <= 8; ++i) {
        uint32_t word = extract(p, i, shift);
        fraction = (fraction + (up ? ~word : word)) * 0x1p-32L;
    }
    *reduced = (up ? -fraction : fraction) * (pi / 2);
    return (quadrant + up) & 3;
}

static int reduce(Real x, Real *r) {
    if (x < pi / 4) { *r = x; return 0; }
    if (x > 0x1p30L) return reduce_large(x, r);
    int n = (int)(x * (2 / pi) + 0.5L);
    /* Multiplication of each 32-bit chunk by n is exact. */
    Real a = x - n * 0x1921fb544p-32L;
    a -= n * 0x42d18469p-64L;
    a -= n * 0x898cc517p-96L;
    *r = a - n * 8.4784276603688996439587014693867e-32L;
    return n & 3;
}

void sincosl(Real x, Real *sine, Real *cosine) {
    if (!isfinite(x)) {
        *sine = *cosine = isnan(x) ? x : domain();
        return;
    }
    Real r;
    int q = reduce(fabsl(x), &r);
    Real z = -r * r, s = 1, c = 1;
    for (int i = 22; i >= 2; i -= 2) {
        s = 1 + z * s / (i * (i + 1));
        c = 1 + z * c / (i * (i - 1));
    }
    s *= r;
    if (q & 1) { Real t = s; s = c; c = -t; }
    if (q & 2) { s = -s; c = -c; }
    *sine = signbit(x) ? -s : s;
    *cosine = c;
}
void sincos(double x, double *s, double *c) {
    Real a, b;
    sincosl(x, &a, &b);
    *s = a;
    *c = b;
}
void sincosf(float x, float *s, float *c) {
    Real a, b;
    sincosl(x, &a, &b);
    *s = a;
    *c = b;
}
Real sinl(Real x) { Real s, c; sincosl(x, &s, &c); return s; }
UNARY(sin)
Real cosl(Real x) { Real s, c; sincosl(x, &s, &c); return c; }
UNARY(cos)
Real tanl(Real x) { Real s, c; sincosl(x, &s, &c); return s / c; }
UNARY(tan)

Real atanl(Real x) {
    Real a = fabsl(x);
    if (isnan(a) || a < 0x1p-33L) return x;
    int invert = a > 1;
    if (invert) a = 1 / a;
    /* Center the angle at 0 or pi/4, then apply the half-angle identity. */
    int centered = a > 0.414213562373095048801688724209698L;
    if (centered) a = (a - 1) / (a + 1);
    Real t = a / (1 + sqrtl(1 + a * a));
    Real r = 2 * odd_series(t, -t * t);
    if (centered) r += pi / 4;
    if (invert) r = pi / 2 - r;
    return copysignl(r, x);
}
UNARY(atan)

Real atan2l(Real y, Real x) {
    if (isnan(x) || isnan(y)) return x + y;
    Real a = fabsl(x), b = fabsl(y);
    Real r;
    if (!b) r = 0;
    else if (a == b) r = pi / 4;
    else if (b > a) r = pi / 2 - atanl(a / b);
    else r = atanl(b / a);
    return copysignl(signbit(x) ? pi - r : r, y);
}
BINARY(atan2)

Real asinl(Real x) {
    if (fabsl(x) > 1) return domain();
    return atan2l(x, sqrtl((1 - x) * (1 + x)));
}
UNARY(asin)
Real acosl(Real x) {
    if (fabsl(x) > 1) return domain();
    return atan2l(sqrtl((1 - x) * (1 + x)), x);
}
UNARY(acos)

static Real half_exp(Real x) {
    Real a = expl(x / 2);
    Real result = (a / 2) * a;
    return isinf(result) && isfinite(x) ? range(result) : result;
}
Real sinhl(Real x) {
    Real a = fabsl(x);
    if (a < 0x1p-33L) return x;
    if (a > 25) return copysignl(half_exp(a), x);
    Real d = expm1l(a);
    return copysignl((d + d / (1 + d)) / 2, x);
}
UNARY(sinh)
Real coshl(Real x) {
    Real a = fabsl(x);
    if (a > 25) return half_exp(a);
    Real e = expl(a);
    return (e + 1 / e) / 2;
}
UNARY(cosh)
Real tanhl(Real x) {
    Real a = fabsl(x);
    if (a > 25) return copysignl(1, x);
    Real d = expm1l(2 * a);
    return copysignl(d / (2 + d), x);
}
UNARY(tanh)

Real asinhl(Real x) {
    Real a = fabsl(x);
    if (a < 0x1p-33L) return x;
    if (a > 0x1p33L) return copysignl(logl(a) + ln2, x);
    return copysignl(log1pl(a + a * a / (1 + sqrtl(1 + a * a))), x);
}
UNARY(asinh)
Real acoshl(Real x) {
    if (x < 1) return domain();
    if (x > 0x1p33L) return logl(x) + ln2;
    return log1pl((x - 1) + sqrtl((x - 1) * (x + 1)));
}
UNARY(acosh)
Real atanhl(Real x) {
    Real a = fabsl(x);
    if (a > 1) return domain();
    if (a == 1) return range(copysignl(HUGE_VALL, x));
    if (a < 0x1p-33L) return x;
    return copysignl(log1pl(2 * a / (1 - a)) / 2, x);
}
UNARY(atanh)

/* Near zero use the integrated power series of exp(-x*x). Evaluate
 * erfc directly in the tail, using the continued fraction obtained by
 * repeated integration by parts of the Gaussian tail integral. */
static Real gaussian(Real x, int complement) {
    static const Real inv_sqrt_pi = 0.564189583547756286948079451560773L;
    if (isnan(x)) return x;
    Real a = fabsl(x);
    if (a < 1.25L) {
        Real t = -a * a, p = 0;
        for (int k = 32; k > 0; --k) p = (1.0L / (2 * k + 1) + t * p) / k;
        Real r = (2 * inv_sqrt_pi * x) * (1 + t * p);
        return complement ? 1 - r : r;
    }
    Real tail = 0;
    if (a < 107 && (complement || a < 7)) {
        Real t = a * a, f = 0;
        for (int k = 12 + (int)(300 / t); k > 0; --k)
            f = (0.5L * k) / (a + f);
        /* Split a to retain the low bits of the exponent in the tail. */
        Real hi = (float)a;
        Real lo = a - hi;
        Real error = (hi * hi - t) + lo * (a + hi);
        tail = expl(-t) * inv_sqrt_pi / (a + f) * expl(-error);
    }
    if (complement) return x < 0 ? 2 - tail : tail;
    return copysignl(1 - tail, x);
}
Real erfl(Real x) { return gaussian(x, 0); }
UNARY(erf)
Real erfcl(Real x) { return gaussian(x, 1); }
UNARY(erfc)

/* Direct series at the two zeros of log Gamma avoids cancellation.
 * log Gamma(2+t) has coefficients (-1)^k (zeta(k)-1)/k for k >= 2,
 * computed by Euler transformation of the alternating zeta series. */
static Real lgamma_two(Real t) {
    static const Real terms[] = {
        3.224670334241132182362076e-1L, -6.735230105319809513324605e-2L,
        2.058080842778454787900092e-2L, -7.385551028673985266273097e-3L,
        2.890510330741523285752988e-3L, -1.192753911703260977113936e-3L,
        5.096695247430424223356548e-4L, -2.231547584535793797614188e-4L,
        9.945751278180853371459589e-5L, -4.492623673813314170020750e-5L,
        2.050721277567069155316650e-5L, -9.439488275268395903987425e-6L,
        4.374866789907487804181793e-6L, -2.039215753801366236781901e-6L,
        9.551412130407419832857180e-7L, -4.492469198764566043294290e-7L,
        2.120718480555466586923136e-7L, -1.004322482396809960872083e-7L,
        4.769810169363980565760193e-8L, -2.271109460894316491031998e-8L,
        1.083865921489695409107492e-8L, -5.183475041970046655121249e-9L,
        2.483674543802478317185009e-9L, -1.192140140586091207442548e-9L,
        5.731367241678862013330195e-10L, -2.759522885124233145178150e-10L,
        1.330476437424448948149716e-10L, -6.422964563838100022082448e-11L,
        3.104424774732227276239216e-11L, -1.502138408075414217093301e-11L,
        7.275974480239079662504550e-12L, -3.527742476575915083615072e-12L,
        1.711991790559617908601084e-12L, -8.315385841420284819798358e-13L,
    };
    Real p = 0;
    for (int k = 33; k >= 0; --k) p = terms[k] + t * p;
    return t * (0.4227843350984671393934879099175976L + t * p);
}

static Real positive_lgamma(Real x) {
    if (x < 0.5L) return lgamma_two(x) - log1pl(x) - logl(x);
    if (x < 1.5L) return lgamma_two(x - 1) - log1pl(x - 1);
    if (x < 16) {
        Real product = 1;
        while (x > 2.5L) product *= --x;
        return lgamma_two(x - 2) + logl(product);
    }
    /* At x >= 16 the remaining Stirling terms are below 2^-70. */
    Real z = 1 / (x * x);
    Real p = -3617.0L / 122400;
    p = 1.0L / 156 + z * p;
    p = -691.0L / 360360 + z * p;
    p = 1.0L / 1188 + z * p;
    p = -1.0L / 1680 + z * p;
    p = 1.0L / 1260 + z * p;
    p = -1.0L / 360 + z * p;
    p = 1.0L / 12 + z * p;
    Real constant = 0.91893853320467274178032973640561764L;
    return (x - 0.5L) * logl(x) - x + (constant + p / x);
}

static Real gamma_log(Real x, int *sign) {
    *sign = 1;
    if (isnan(x) || isinf(x)) return fabsl(x);
    if (x > 0) return positive_lgamma(x);
    if (x == truncl(x)) {
        if (!x && signbit(x)) *sign = -1;
        return range(HUGE_VALL);
    }
    if (x > -0x1p-63L) { *sign = -1; return -logl(-x); }
    /* Reflect across zero. Reduce x before multiplying by pi, preserving
     * the distance to the nearest pole even for very large arguments. */
    Real r = remainderl(x, 2);
    if (fabsl(r) > 0.5L) r = copysignl(1 - fabsl(r), r);
    *sign = r < 0 ? -1 : 1;
    return logl(pi) - logl(fabsl(sinl(pi * r))) - positive_lgamma(1 - x);
}
int signgam;
Real lgammal(Real x) { return gamma_log(x, &signgam); }
UNARY(lgamma)
Real tgammal(Real x) {
    if (x && fabsl(x) < 0x1p-64L) {
        Real r = 1 / x;
        return isinf(r) ? range(r) : r;
    }
    if (x < 0 && truncl(x) == x) return domain();
    if (x > 0 && x <= 32 && truncl(x) == x) {
        Real product = 1;
        while (x > 1) product *= --x;
        return product;
    }
    int sign;
    Real magnitude = gamma_log(x, &sign);
    return sign * expl(magnitude);
}
UNARY(tgamma)

#include "fused.h"
