/*
 * C11 complex functions for the standalone library. The kernels operate on
 * real components to preserve signed zeros at cuts, and use extended precision
 * for intermediate values. As in elementary.c, assume round-to-nearest.
 */
#define _GNU_SOURCE
#include <complex.h>
#include <float.h>
#include <math.h>

typedef long double Real;
typedef float _Complex CF;
typedef double _Complex CD;
typedef long double _Complex CL;

static CL pair(Real x, Real y) { return CMPLXL(x, y); }
static CL times_i(CL z) { return pair(-__imag__ z, __real__ z); }
static CL div_i(CL z) { return pair(__imag__ z, -__real__ z); }

#define ACCESS(suffix, real_type, complex_type, make) \
    real_type (creal##suffix)(complex_type z) { return __real__ z; } \
    real_type (cimag##suffix)(complex_type z) { return __imag__ z; } \
    complex_type (conj##suffix)(complex_type z) { return make(__real__ z, -__imag__ z); } \
    real_type (cabs##suffix)(complex_type z) { return hypotl(__real__ z, __imag__ z); } \
    real_type (carg##suffix)(complex_type z) { return atan2l(__imag__ z, __real__ z); }
ACCESS(f, float, CF, CMPLXF)
ACCESS(, double, CD, CMPLX)
ACCESS(l, Real, CL, CMPLXL)

#define WRAP(name) \
    CF (name##f)(CF z) { \
        CL w = (name##l)(pair(__real__ z, __imag__ z)); \
        return CMPLXF(__real__ w, __imag__ w); \
    } \
    CD (name)(CD z) { \
        CL w = (name##l)(pair(__real__ z, __imag__ z)); \
        return CMPLX(__real__ w, __imag__ w); \
    }

CL (cprojl)(CL z) {
    Real x = __real__ z, y = __imag__ z;
    if (isinf(x) || isinf(y)) return pair(HUGE_VALL, copysignl(0, y));
    return z;
}
WRAP(cproj)

CL (csqrtl)(CL z) {
    Real x = __real__ z, y = __imag__ z;
    if (isinf(y)) return pair(HUGE_VALL, y);
    if (isinf(x)) {
        Real small = isnan(y) ? y : 0;
        if (x < 0) return pair(small, copysignl(HUGE_VALL, y));
        return pair(x, copysignl(small, y));
    }
    if (isnan(x) || isnan(y)) return pair(NAN, NAN);
    if (!y) {
        if (x < 0) return pair(0, copysignl(sqrtl(-x), y));
        return pair(sqrtl(fabsl(x)), y);
    }
    /* Compute the larger component without subtraction, then recover the
     * smaller one from 2uv = y. Scale the radicand by a power of four. */
    Real a = fabsl(x), b = fabsl(y);
    int e;
    frexpl(fmaxl(a, b), &e);
    e -= e % 2;
    Real p = scalbnl(a, -e), q = scalbnl(b, -e);
    Real u = scalbnl(sqrtl((hypotl(p, q) + p) / 2), e / 2);
    Real v = b / (2 * u);
    if (x < 0) return pair(v, copysignl(u, y));
    return pair(u, copysignl(v, y));
}
WRAP(csqrt)

/* log(hypot(x,y)) without overflowing the radius. Near the unit circle
 * evaluate x^2 + y^2 - 1 with the two residuals of the smaller square. */
static Real log_radius(Real x, Real y) {
    if (isinf(x) || isinf(y)) return HUGE_VALL;
    if (isnan(x) || isnan(y)) return NAN;
    Real a = fabsl(x), b = fabsl(y);
    if (a < b) { Real t = a; a = b; b = t; }
    if (!b) return logl(a);
    if (a >= 0.5L && a <= 1.5L) {
        Real square = b * b;
        Real hi = square - 1;
        Real lo = (square - (hi + 1)) + fmal(b, b, -square);
        return log1pl(fmal(a, a, hi) + lo) / 2;
    }
    Real ratio = b / a;
    return logl(a) + log1pl(ratio * ratio) / 2;
}

CL (clogl)(CL z) {
    Real x = __real__ z, y = __imag__ z;
    return pair(log_radius(x, y), atan2l(y, x));
}
WRAP(clog)

static CL polar(Real exponent, Real angle) {
    if (!angle) return pair(expl(exponent), angle);
    if (!isfinite(angle)) {
        if (exponent == -HUGE_VALL) return pair(0, copysignl(0, angle));
        return pair(exponent == HUGE_VALL ? HUGE_VALL : NAN, NAN);
    }
    Real s, c;
    sincosl(angle, &s, &c);
    /* A tiny trigonometric factor can keep its component finite even
     * when the unscaled exponential overflows. */
    if (exponent > 11000) {
        Real t = expl(exponent / 2);
        return pair(c ? (c * t) * t : c, s ? (s * t) * t : s);
    }
    Real scale = expl(exponent);
    return pair(scale * c, scale * s);
}

CL (cexpl)(CL z) { return polar(__real__ z, __imag__ z); }
WRAP(cexp)

/* Small integral powers avoid amplification of argument error, especially
 * when the result lies on an axis. Bounds keep the intermediates finite. */
static CL integer_power(Real x, Real y, int n) {
    if (n < 0) {
        Real d = x * x + y * y;
        x /= d;
        y = -y / d;
        n = -n;
    }
    Real a = 1, b = 0;
    while (n) {
        if (n & 1) {
            Real t = a * x - b * y;
            b = a * y + b * x;
            a = t;
        }
        n >>= 1;
        if (n) {
            Real t = (x - y) * (x + y);
            y = 2 * x * y;
            x = t;
        }
    }
    return pair(a, b);
}

/* Axis arguments are exact multiples of pi/2. Reduce the exponent before
 * multiplying by pi, including when a very large integer is supplied. */
static CL axis_power(Real x, Real y, Real u) {
    int quadrant;
    Real step = x < 0 ? 0.5L : 1;
    Real remainder = remquol(u, step, &quadrant);
    Real s, c;
    sincosl((remainder / step) * 1.57079632679489661923132169163975144L, &s, &c);
    if (quadrant & 1) { Real t = s; s = c; c = -t; }
    if (quadrant & 2) { s = -s; c = -c; }
    if (signbit(y)) s = -s;
    Real radius = powl(fabsl(x ? x : y), u);
    return pair(c ? c * radius : c, s ? s * radius : s);
}

CL (cpowl)(CL z, CL w) {
    Real x = __real__ z, y = __imag__ z;
    Real u = __real__ w, v = __imag__ w;
    if (!v && isfinite(u) && isfinite(x) && isfinite(y) && (x || y)) {
        if (!u) return pair(1, 0);
        if (u == 1) return z;
        if (u == 0.5L) return (csqrtl)(z);
        if (!y && x > 0) return pair(powl(x, u), copysignl(0, y * u));
        if (!y || !x) return axis_power(x, y, u);
        Real m = fmaxl(fabsl(x), fabsl(y));
        if (fabsl(u) <= 32 && u == truncl(u) && m >= 0x1p-480L && m <= 0x1p480L)
            return integer_power(x, y, (int)u);
    }
    Real log_r = log_radius(x, y), theta = atan2l(y, x);
    Real exponent = u * log_r - v * theta;
    Real angle = u * theta + v * log_r;
    /* A zero times infinity can obscure both components of the product.
     * Recover its direction by factoring out the infinite magnitudes. */
    if (isnan(exponent) && isnan(angle) && (isinf(log_r) || isinf(u) || isinf(v))) {
        if (isinf(log_r)) {
            log_r = copysignl(1, log_r);
            theta = copysignl(0, theta);
        }
        if (isinf(u) || isinf(v)) {
            u = copysignl(isinf(u) ? 1 : 0, u);
            v = copysignl(isinf(v) ? 1 : 0, v);
        } else {
            if (isnan(u)) u = copysignl(0, u);
            if (isnan(v)) v = copysignl(0, v);
        }
        exponent = HUGE_VALL * (u * log_r - v * theta);
        angle = HUGE_VALL * (u * theta + v * log_r);
    }
    return polar(exponent, angle);
}
CD (cpow)(CD z, CD w) {
    CL r = (cpowl)(pair(__real__ z, __imag__ z), pair(__real__ w, __imag__ w));
    return CMPLX(__real__ r, __imag__ r);
}
CF (cpowf)(CF z, CF w) {
    CL r = (cpowl)(pair(__real__ z, __imag__ z), pair(__real__ w, __imag__ w));
    return CMPLXF(__real__ r, __imag__ r);
}

/* Hyperbolic identities separate growth in the real component from
 * periodicity in the imaginary one. Beyond 25 the decaying term is below
 * extended precision, so sinh and cosh share an exponential magnitude. */
static CL hyperbolic(CL z, int cosine) {
    Real x = __real__ z, y = __imag__ z;
    if (!isfinite(y)) {
        if (isinf(x)) return pair(HUGE_VALL, NAN);
        if (!x) return cosine ? pair(NAN, 0) : pair(x, NAN);
        return pair(NAN, NAN);
    }
    if (isnan(x)) return pair(NAN, y ? NAN : y);
    Real s, c;
    sincosl(y, &s, &c);
    if (fabsl(x) > 25) {
        Real t = expl(fabsl(x) / 2);
        if (signbit(x)) {
            if (cosine) s = -s;
            else c = -c;
        }
        return pair(c ? (t * c) * (t / 2) : c, s ? (t * s) * (t / 2) : s);
    }
    Real sh = sinhl(x), ch = coshl(x);
    return cosine ? pair(ch * c, sh * s) : pair(sh * c, ch * s);
}
CL (csinhl)(CL z) { return hyperbolic(z, 0); }
WRAP(csinh)
CL (ccoshl)(CL z) { return hyperbolic(z, 1); }
WRAP(ccosh)

CL (ctanhl)(CL z) {
    Real x = __real__ z, y = __imag__ z;
    if (!y) return pair(tanhl(x), y);
    if (!isfinite(y)) {
        if (isinf(x)) return pair(copysignl(1, x), copysignl(0, y));
        return pair(x ? NAN : x, NAN);
    }
    if (!x) return pair(x, tanl(y));
    Real s, c;
    sincosl(y, &s, &c);
    Real a = fabsl(x);
    if (a > 25) return pair(copysignl(1, x), (4 * s * c) * expl(-2 * a));
    /* This sum of squares avoids cancellation near poles. */
    Real h = sinhl(x);
    Real d = h * h + c * c;
    return pair(h * coshl(x) / d, s * c / d);
}
WRAP(ctanh)

CL (csinl)(CL z) {
    if (!isfinite(__real__ z) && isinf(__imag__ z)) return pair(NAN, HUGE_VALL);
    return div_i((csinhl)(times_i(z)));
}
WRAP(csin)
CL (ccosl)(CL z) { return (ccoshl)(times_i(z)); }
WRAP(ccos)
CL (ctanl)(CL z) { return div_i((ctanhl)(times_i(z))); }
WRAP(ctan)

/* Let A be half the sum of distances to +1 and -1. For principal acos
 * the real part is atan2(sqrt(A^2-x^2),x), and the magnitude of the
 * imaginary part is acosh(A). The same two quantities give asin/acosh.
 * Compute A-max(1,|x|) by rationalizing both distances, retaining |y|
 * outside the square root when y^2 could underflow. */
enum inverse_kind { ASIN, ACOS, ACOSH };

static CL inverse(CL z, enum inverse_kind kind) {
    Real x = __real__ z, y = __imag__ z;
    Real m = fabsl(x), n = fabsl(y);
    Real v, height;
    if (isinf(m) || isinf(n)) {
        v = n;
        height = HUGE_VALL;
    } else if (isnan(m) || isnan(n)) {
        v = !m ? 1 : NAN;
        height = NAN;
    } else if (m > 0x1p64L || n > 0x1p64L) {
        v = n;
        height = log_radius(m, n) + 0.693147180559945309417232121458176568L;
    } else if (m == 1) {
        Real q = (1 + n / (hypotl(2, n) + 2)) / 2;
        Real delta = n * q;
        v = sqrtl(n) * sqrtl(q * (2 + delta));
        height = log1pl(delta + v);
    } else {
        Real d = fabsl(m - 1);
        Real q = (1 / (hypotl(m + 1, n) + (m + 1)) + 1 / (hypotl(d, n) + d)) / 2;
        Real delta = n * (n * q);
        Real a = fmaxl(1, m) + delta;
        if (m < 1) {
            v = sqrtl((d + delta) * (a + m));
            height = log1pl(delta + n * sqrtl(q * (a + 1)));
        } else {
            v = n * sqrtl(q * (a + m));
            height = log1pl(d + delta + sqrtl((d + delta) * (a + 1)));
        }
    }
    if (kind == ASIN) return pair(atan2l(x, v), copysignl(height, y));
    Real angle = atan2l(v, x);
    if (kind == ACOS) return pair(angle, -copysignl(height, y));
    return pair(height, copysignl(angle, y));
}
CL (casinl)(CL z) { return inverse(z, ASIN); }
WRAP(casin)
CL (cacosl)(CL z) { return inverse(z, ACOS); }
WRAP(cacos)
CL (cacoshl)(CL z) { return inverse(z, ACOSH); }
WRAP(cacosh)
CL (casinhl)(CL z) { return div_i((casinl)(times_i(z))); }
WRAP(casinh)

CL (catanhl)(CL z) {
    Real x = __real__ z, y = __imag__ z;
    Real m = fabsl(x), n = fabsl(y);
    if (isinf(m) || isinf(n))
        return pair(copysignl(0, x), isnan(y) ? y : atan2l(copysignl(1, y), 0));
    if (isnan(m) || isnan(n)) return pair(x ? NAN : x, NAN);
    if (m == 1 && !n) return pair(copysignl(HUGE_VALL, x), y);
    if (m > 0x1p64L || n > 0x1p64L) {
        Real scale = fmaxl(m, n);
        Real a = x / scale, b = y / scale;
        return pair((a / (a * a + b * b)) / scale, atan2l(copysignl(1, y), 0));
    }
    /* Split the logarithms near a pole to avoid dividing by a tiny y^2. */
    Real re;
    if (m == 1 && n < 0.25L) re = (log_radius(2, n) - logl(n)) / 2;
    else re = log1pl(4 * m / ((m - 1) * (m - 1) + n * n)) / 4;
    Real im = atan2l(2 * y, (1 - m) * (1 + m) - n * n) / 2;
    return pair(copysignl(re, x), im);
}
WRAP(catanh)
CL (catanl)(CL z) { return div_i((catanhl)(times_i(z))); }
WRAP(catan)
