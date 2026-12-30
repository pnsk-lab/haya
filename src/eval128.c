#include "parse.h"

/* Evaluate the target's 128-bit integers even when the compiler building
   Haya has only 64-bit arithmetic. Both limbs always hold unsigned bits. */
typedef struct {
    uint64_t lo, hi;
} Wide;

#define SIGN64 (1ULL << 63)

static Wide negate(Wide x) {
    x.lo = -x.lo;
    x.hi = ~x.hi + !x.lo;
    return x;
}

static Wide subtract(Wide x, Wide y) {
    x.hi -= y.hi + (x.lo < y.lo);
    x.lo -= y.lo;
    return x;
}

static bool less(Wide x, Wide y) {
    return x.hi == y.hi ? x.lo < y.lo : x.hi < y.hi;
}

/* The mixed terms need 65 bits in total. Accumulate them in two steps,
   propagating the carry from the low 32-bit column before each step. */
static uint64_t multiply_high(uint64_t x, uint64_t y) {
    uint64_t a = (uint32_t)x, b = x >> 32;
    uint64_t c = (uint32_t)y, d = y >> 32;
    uint64_t first = b * c + ((a * c) >> 32);
    uint64_t second = a * d + (uint32_t)first;
    return b * d + (first >> 32) + (second >> 32);
}

/* The separate cases for 0 and 64 avoid any limb shift by its width. */
static Wide left(Wide x, unsigned n) {
    if (n >= 64) {
        x.hi = x.lo << (n - 64);
        x.lo = 0;
    } else if (n) {
        x.hi = (x.hi << n) | (x.lo >> (64 - n));
        x.lo <<= n;
    }
    return x;
}

static Wide right(Wide x, unsigned n, bool arithmetic_shift) {
    if (n >= 64) {
        x.lo = arithmetic_shift ? (uint64_t)((int64_t)x.hi >> (n - 64)) : x.hi >> (n - 64);
        x.hi = arithmetic_shift && (x.hi & SIGN64) ? UINT64_MAX : 0;
    } else if (n) {
        x.lo = (x.lo >> n) | (x.hi << (64 - n));
        x.hi = arithmetic_shift ? (uint64_t)((int64_t)x.hi >> n) : x.hi >> n;
    }
    return x;
}

static unsigned bits(uint64_t n) {
    unsigned count = 0;
    for (unsigned step = 32; step; step >>= 1) {
        if (n >> step) {
            n >>= step;
            count += step;
        }
    }
    return count + (unsigned)n;
}

static unsigned width(Wide x) {
    return x.hi ? 64 + bits(x.hi) : bits(x.lo);
}

static bool divide(Wide x, Wide y, bool uns, bool rem, Wide *out) {
    if (!(y.hi | y.lo))
        return false;
    if (!uns && x.hi == SIGN64 && !x.lo && y.hi == UINT64_MAX && y.lo == UINT64_MAX)
        return false; /* minimum / -1 cannot fit */
    bool nx = !uns && (x.hi & SIGN64);
    bool ny = !uns && (y.hi & SIGN64);
    if (nx)
        x = negate(x);
    if (ny)
        y = negate(y);

    Wide q = {0};
    if (!x.hi && !y.hi) {
        q.lo = x.lo / y.lo;
        x.lo %= y.lo;
    } else if (!less(x, y)) {
        /* Align the leading ones. Each step produces one quotient bit
           and leaves x as the remainder after that subtraction. */
        unsigned shift = width(x) - width(y);
        y = left(y, shift);
        for (;;) {
            q = left(q, 1);
            if (!less(x, y)) {
                x = subtract(x, y);
                q.lo |= 1;
            }
            if (!shift)
                break;
            --shift;
            y = right(y, 1, false);
        }
    }
    *out = rem ? x : q;
    if (rem ? nx : nx != ny)
        *out = negate(*out);
    return true;
}

/* Conversion to binary32/64 must round only once. Keep the leading
   64 bits and OR all discarded bits into the low bit, which lies below
   either rounding bit. Extended precision instead needs all 64 bits, so
   let x87 perform its one rounding in the addition of two exact terms. */
static long double to_real(Wide x, bool uns, Type *to) {
    bool negative = !uns && (x.hi & SIGN64);
    if (negative)
        x = negate(x);
    long double value;
    if (!x.hi) {
        value = (long double)x.lo;
    } else if (to->kind == TY_LDOUBLE) {
        value = (long double)x.hi * 0x1p64L + (long double)x.lo;
    } else {
        unsigned shift = bits(x.hi);
        uint64_t top = right(x, shift, false).lo;
        if (x.lo << (64 - shift))
            top |= 1;
        value = (long double)top * (long double)(1ULL << (shift - 1)) * 2;
    }
    if (negative)
        value = -value;
    if (to->kind == TY_FLOAT)
        return (float)value;
    if (to->kind == TY_DOUBLE)
        return (double)value;
    return value;
}

static bool from_real(long double f, bool uns, Wide *out) {
    /* Truncate toward zero. The predecessor of -2^127 is already at
       least one integer away in every supported source format. */
    if (uns ? !(f > -1 && f < 0x1p128L) : !(f >= -0x1p127L && f < 0x1p127L))
        return false;
    bool negative = f < 0;
    if (negative)
        f = -f;
    out->hi = (uint64_t)(f * 0x1p-64L);
    out->lo = (uint64_t)(f - (long double)out->hi * 0x1p64L);
    if (negative)
        *out = negate(*out);
    return true;
}

/* Wide values use Constant.i for the low word just like narrow values.
   eval.c handles conversion to narrower integers and scalar truth tests. */
bool eval128(NodeKind op, Type *from, Type *to, Constant *v, Constant *rhs) {
    Wide x;
    if (op == N_CAST && !int128(from)) {
        if (!floating(from)) {
            /* GNU x86-64 widens pointers through signed pointer width. */
            bool sign_extend = from->kind == TY_PTR || !from->is_unsigned;
            v->hi = sign_extend && v->i < 0 ? UINT64_MAX : 0;
            return true;
        }
        if (!from_real(v->f, to->is_unsigned, &x))
            return false;
    } else {
        x.lo = (uint64_t)v->i;
        x.hi = v->hi;
    }

    if (op == N_CAST) {
        if (floating(to)) {
            v->f = to_real(x, from->is_unsigned, to);
            return true;
        }
    } else if (op == N_NEG) {
        x = negate(x);
    } else if (op == N_BITNOT) {
        x.lo = ~x.lo;
        x.hi = ~x.hi;
    } else if (op == N_SHL || op == N_SHR) {
        if ((uint64_t)rhs->i >= 128)
            return false;
        unsigned shift = (unsigned)rhs->i;
        x = op == N_SHL ? left(x, shift) : right(x, shift, !from->is_unsigned);
    } else {
        Wide y = { (uint64_t)rhs->i, rhs->hi };
        switch (op) {
        case N_ADD:
            x.lo += y.lo;
            x.hi += y.hi + (x.lo < y.lo);
            break;
        case N_SUB:
            x = subtract(x, y);
            break;
        case N_MUL:
            x.hi = x.hi * y.lo + x.lo * y.hi + multiply_high(x.lo, y.lo);
            x.lo *= y.lo;
            break;
        case N_DIV: case N_MOD:
            if (!divide(x, y, from->is_unsigned, op == N_MOD, &x))
                return false;
            break;
        case N_BITAND: x.lo &= y.lo; x.hi &= y.hi; break;
        case N_BITOR:  x.lo |= y.lo; x.hi |= y.hi; break;
        case N_BITXOR: x.lo ^= y.lo; x.hi ^= y.hi; break;
        case N_EQ: case N_NE: case N_LT: case N_GT: case N_LE: case N_GE:
            if (!from->is_unsigned) {
                x.hi ^= SIGN64;
                y.hi ^= SIGN64;
            }
            v->hi = 0;
            if (op == N_EQ || op == N_NE)
                v->i = (x.lo == y.lo && x.hi == y.hi) == (op == N_EQ);
            else if (op == N_LT || op == N_GE)
                v->i = less(x, y) == (op == N_LT);
            else
                v->i = less(y, x) == (op == N_GT);
            return true;
        default:
            return false;
        }
    }
    v->i = (int64_t)x.lo;
    v->hi = x.hi;
    return true;
}
