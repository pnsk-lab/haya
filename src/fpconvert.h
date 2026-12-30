#ifndef HAYA_FPCONVERT_H
#define HAYA_FPCONVERT_H

/* Private conversion routines shared by the literal reader and the
   standalone runtime. Neither requires a system strtod implementation. */
#include <float.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

_Static_assert(sizeof(long double) == 16 && LDBL_MANT_DIG == 64 &&
               LDBL_MAX_EXP == 16384, "Haya requires the x87 long double ABI");

enum { FP_SINGLE, FP_DOUBLE, FP_EXTENDED };
enum { FP_OK, FP_TINY, FP_UNDERFLOW, FP_OVERFLOW };

typedef struct {
    long double value;
    int status;
} FpValue;

/* Convert nonnegative C floating constants to binary32, binary64 or the
   x86 extended format. Use integer arithmetic and a single nearest-even
   rounding at the literal's precision. No locale or host rounding modes. */

typedef struct {
    int bits, emin, emax;
    int dec_min, dec_max; /* orders of half the least subnormal and of max */
    int digits;            /* exact decimal prefix needed for rounding */
} FpFormat;

static const FpFormat fp_formats[] = {
    {24,   -126,   127,   -46,   38,   128},
    {53,  -1022,  1023,  -324,  308,   800},
    {64, -16382, 16383, -4951, 4932, 11600}
};

/* FpValue.value is an x87 extended value even for f/F and unsuffixed constants.
   Widen the rounded result exactly by placing its significand directly. */
static void fp_store(FpValue *out, uint64_t m, unsigned short exp) {
    unsigned char *s = (unsigned char *)&out->value;
    memset(s, 0, sizeof(out->value));
    memcpy(s, &m, sizeof(m));
    memcpy(s + 8, &exp, sizeof(exp));
}

static void fp_out_of_range(FpValue *out, bool high) {
    out->status = high ? FP_OVERFLOW : FP_UNDERFLOW;
    if (high)
        fp_store(out, 1ULL << 63, 0x7fff);
    else
        fp_store(out, 0, 0);
}

/* Classify the fraction after the retained bits. The upper quarter is
   relevant only for detecting tininess at the smallest normal number. */
enum { FP_EXACT = -2, FP_LESS, FP_HALF, FP_MORE, FP_UPPER };

static void fp_finish(FpValue *out, const FpFormat *fmt, int e,
                      uint64_t q, int tail) {
    /* IEEE tininess after rounding uses full precision and an unbounded
       exponent. Immediately below the normal range, that adds one bit. */
    if (e < fmt->emin && tail != FP_EXACT &&
        !(tail == FP_UPPER && q == (1ULL << (fmt->bits - 1)) - 1))
        out->status = FP_TINY;
    if (tail > FP_HALF || (tail == FP_HALF && (q & 1))) {
        q++;
        if (!q || (fmt->bits < 64 && (q >> fmt->bits))) {
            e++;
            q = 1ULL << (fmt->bits - 1);
        }
    }
    if (!q || e > fmt->emax) {
        fp_out_of_range(out, q != 0);
        return;
    }
    if (e < fmt->emin)
        e = fmt->emin;
    q <<= 64 - fmt->bits;
    /* Subnormal binary32 / binary64 values become normal after widening. */
    while (!(q >> 63) && e > -16382) {
        e--;
        q <<= 1;
    }
    fp_store(out, q, (q >> 63) ? e + 16383 : 0);
}

static int fp_precision(const FpFormat *fmt, int e) {
    if (e > fmt->emax)
        return -1;
    return fmt->bits - (e < fmt->emin ? fmt->emin - e : 0);
}

static int fp_bitlen(uint64_t v) {
    int n = 1;
    if (v >> 32) { v >>= 32; n += 32; }
    if (v >> 16) { v >>= 16; n += 16; }
    if (v >> 8)  { v >>=  8; n +=  8; }
    if (v >> 4)  { v >>=  4; n +=  4; }
    if (v >> 2)  { v >>=  2; n +=  2; }
    return n + (int)(v >> 1);
}

/* Most constants fit entirely in two machine words: (n / d) * 2^scale.
   Normalize, take leading 1, then perform long division in chunks which
   leave enough headroom to shift the remainder without overflow. */
static void fp_small_ratio(FpValue *out, const FpFormat *fmt,
                           uint64_t n, uint64_t d, int scale) {
    if (d == 1) {
        int bits = fp_bitlen(n);
        int e = scale + bits - 1;
        int k = fp_precision(fmt, e);
        if (k < 0) {
            fp_out_of_range(out, e > fmt->emax);
            return;
        }
        int drop = bits - k;
        if (drop <= 0) {
            fp_finish(out, fmt, e, n << -drop, FP_EXACT);
        } else {
            uint64_t midpoint = 1ULL << (drop - 1);
            uint64_t rest = n & (midpoint | (midpoint - 1));
            uint64_t q = drop == 64 ? 0 : n >> drop;
            int tail = !rest ? FP_EXACT : rest < midpoint ? FP_LESS :
                       rest == midpoint ? FP_HALF :
                       rest - midpoint >= midpoint / 2 ? FP_UPPER : FP_MORE;
            fp_finish(out, fmt, e, q, tail);
        }
        return;
    }

    int shift = fp_bitlen(n) - fp_bitlen(d);
    if (shift < 0)
        n <<= -shift;
    else
        d <<= shift;
    int e = scale + shift;
    uint64_t r;
    if (n < d) {
        e--;
        r = n - (d - n);
    } else {
        r = n - d;
    }
    int k = fp_precision(fmt, e);
    if (k < 0) {
        fp_out_of_range(out, e > fmt->emax);
        return;
    }
    if (!k) {
        fp_finish(out, fmt, e, 0, r ? FP_MORE : FP_HALF);
        return;
    }
    uint64_t q = 1;
    int room = 64 - fp_bitlen(d);
    for (int left = k - 1; left > 0;) {
        if (!r) {
            q <<= left;
            break;
        }
        if (room < 4) {
            bool bit = r >= d - r;
            q = (q << 1) | bit;
            r = bit ? r - (d - r) : r + r;
            left--;
        } else {
            int take = left < room ? left : room;
            uint64_t v = r << take;
            q = (q << take) | (v / d);
            r = v % d;
            left -= take;
        }
    }
    int tail = !r ? FP_EXACT : r < d - r ? FP_LESS :
               r == d - r ? FP_HALF : d - r <= d / 4 ? FP_UPPER : FP_MORE;
    fp_finish(out, fmt, e, q, tail);
}

static const uint64_t fp_five[] = {
    1, 5, 25, 125, 625, 3125, 15625, 78125, 390625, 1953125,
    9765625, 48828125, 244140625, 1220703125, 6103515625,
    30517578125, 152587890625, 762939453125, 3814697265625,
    19073486328125, 95367431640625, 476837158203125,
    2384185791015625, 11920928955078125, 59604644775390625,
    298023223876953125, 1490116119384765625, 7450580596923828125
};

/* Rounding boundaries are exact dyadic rationals. The longest significant
   decimal expansion of one is bounded by the digits of (2^65-1)*5^16446.
   Our retained digits exceed this bound even when truncating very long
   source tokens. A sticky bit therefore resolves the only ambiguous case:
   a retained prefix that lies exactly on a rounding boundary.

   11600 decimal digits and the largest possible denominator 5^16550
   both need less than 39000 bits. Keep spare space for normalization. */
typedef struct {
    int len;
    uint32_t w[1232];
} FpBig;

static void fp_mul_add(FpBig *a, uint32_t m, uint32_t add) {
    uint64_t carry = add;
    for (int i = 0; i < a->len; i++) {
        carry += (uint64_t)a->w[i] * m;
        a->w[i] = (uint32_t)carry;
        carry >>= 32;
    }
    if (carry)
        a->w[a->len++] = carry;
}

static void fp_left_shift(FpBig *a, int count) {
    if (count % 32)
        fp_mul_add(a, 1u << (count % 32), 0);
    int words = count / 32;
    if (words) {
        memmove(a->w + words, a->w, a->len * sizeof(uint32_t));
        memset(a->w, 0, words * sizeof(uint32_t));
        a->len += words;
    }
}

static int fp_compare(const FpBig *a, const FpBig *b) {
    if (a->len != b->len)
        return a->len > b->len ? 1 : -1;
    for (int i = a->len - 1; i >= 0; i--)
        if (a->w[i] != b->w[i])
            return a->w[i] > b->w[i] ? 1 : -1;
    return 0;
}

static void fp_subtract(FpBig *a, const FpBig *b) {
    uint64_t borrow = 0;
    for (int i = 0; i < b->len || borrow; i++) {
        uint64_t v = a->w[i];
        if (i < b->len)
            borrow += b->w[i];
        a->w[i] = (uint32_t)(v - borrow);
        borrow = v < borrow;
    }
    while (a->len && !a->w[a->len - 1])
        a->len--;
}

static unsigned fp_value_of(char c) {
    return c <= '9' ? c - '0' : (c | 32) - 'a' + 10;
}

/* Exact fallback for large significands and exponents. */
static void fp_large_ratio(FpValue *out, const FpFormat *fmt, bool hex,
                           const char *p, int len, int scale, bool sticky) {
    FpBig n, d;
    n.len = 0;
    d.len = 1;
    d.w[0] = 1;
    while (len > 0) {
        uint32_t mul = 1, add = 0;
        int radix = hex ? 16 : 10;
        int group = hex ? 7 : 9;
        while (len && group) {
            char c = *p++;
            if (c == '.' || c == '\'')
                continue;
            add = add * radix + fp_value_of(c);
            mul *= radix;
            group--;
            len--;
        }
        fp_mul_add(&n, mul, add);
    }

    if (!hex) {
        FpBig *a = scale >= 0 ? &n : &d;
        int k = scale >= 0 ? scale : -scale;
        while (k >= 13) {
            fp_mul_add(a, fp_five[13], 0);
            k -= 13;
        }
        if (k)
            fp_mul_add(a, fp_five[k], 0);
    }

    int shift = (n.len - d.len) * 32
              + fp_bitlen(n.w[n.len - 1]) - fp_bitlen(d.w[d.len - 1]);
    if (shift >= 0)
        fp_left_shift(&d, shift);
    else
        fp_left_shift(&n, -shift);
    int e = scale + shift;
    if (fp_compare(&n, &d) < 0) {
        fp_mul_add(&n, 2, 0);
        e--;
    }
    int k = fp_precision(fmt, e);
    if (k < 0) {
        fp_out_of_range(out, e > fmt->emax);
        return;
    }
    uint64_t q = 0;
    for (int i = 0; i < k; i++) {
        q <<= 1;
        if (fp_compare(&n, &d) >= 0) {
            fp_subtract(&n, &d);
            q |= 1;
        }
        fp_mul_add(&n, 2, 0);
    }
    int tail = fp_compare(&n, &d);
    if (!n.len && !sticky) {
        tail = FP_EXACT;
    } else if (tail == FP_HALF && sticky) {
        tail = FP_MORE;
    } else if (tail > FP_HALF && e < fmt->emin) {
        fp_subtract(&n, &d);
        fp_mul_add(&n, 2, 0);
        if (fp_compare(&n, &d) >= 0)
            tail = FP_UPPER;
    }
    fp_finish(out, fmt, e, q, tail);
}

/* [start, end) is a validated, unsigned, suffix-free C floating number.
   A hexadecimal span includes 0x. A radix point or exponent may be absent.
   The caller has already selected FP_SINGLE, FP_DOUBLE or FP_EXTENDED. */
static void fp_convert(FpValue *out, const char *start, const char *end,
                       bool hex, int kind) {
    out->status = FP_OK;
    const FpFormat *fmt = &fp_formats[kind];
    const char *p = start + (hex ? 2 : 0);
    const char *first = NULL;
    int64_t frac = 0, count = 0, len = 0;
    int small_limit = hex ? 16 : 19;
    int step = hex ? 4 : 1;
    int marker = hex ? 'p' : 'e';
    bool point = false;
    uint64_t m = 0, significant = 0;
    while (p != end && (*p | 32) != marker) {
        char c = *p++;
        if (c == '.') {
            point = true;
            continue;
        }
        if (c == '\'')
            continue;
        frac += point;
        unsigned v = fp_value_of(c);
        if (!first) {
            if (!v)
                continue;
            first = p - 1;
        }
        if (++count <= small_limit)
            m = m * (hex ? 16 : 10) + v;
        if (v) {
            len = count;
            significant = m;
        }
    }
    if (!len) {
        fp_store(out, 0, 0);
        return;
    }

    int64_t scale = 0;
    if (p != end) {
        p++;
        bool neg = *p == '-';
        if (neg || *p == '+')
            p++;
        /* Larger exponents dominate any span in the target address space. */
        while (p < end && scale < (1LL << 58)) {
            if (*p != '\'')
                scale = scale * 10 + (*p - '0');
            p++;
        }
        if (neg)
            scale = -scale;
    }
    scale += (count - len - frac) * step;
    int64_t order = scale + (len - 1) * step;
    int low = hex ? fmt->emin - fmt->bits - 3 : fmt->dec_min;
    int high = hex ? fmt->emax : fmt->dec_max;
    if (order < low || order > high) {
        fp_out_of_range(out, order > high);
        return;
    }

    if (len <= small_limit) {
        if (hex || !scale) {
            fp_small_ratio(out, fmt, significant, 1, scale);
            return;
        }
        if (scale < 0 && scale >= -27) {
            fp_small_ratio(out, fmt, significant, fp_five[-scale], scale);
            return;
        }
        if (scale > 0 && scale <= 27 && significant <= UINT64_MAX / fp_five[scale]) {
            fp_small_ratio(out, fmt, significant * fp_five[scale], 1, scale);
            return;
        }
    }

    int limit = hex ? 17 : fmt->digits;
    bool sticky = len > limit;
    if (sticky) {
        scale += (len - limit) * step;
        len = limit;
    }
    fp_large_ratio(out, fmt, hex, first, len, scale, sticky);
}

#endif
