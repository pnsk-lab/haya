/* A byte-oriented formatter for Haya's LP64 static runtime. */
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wchar.h>

enum { FIXED, GROW, STREAM, DESCRIPTOR, FORWARD };

typedef struct {
    bool (*send)(void *, const char *, size_t);
    void *ctx;
} Forward;

typedef struct {
    int mode;
    char *buf;
    size_t cap;    /* Writable bytes, not counting a string's terminator. */
    size_t used;
    size_t total;  /* Includes bytes discarded by snprintf. */
    union {
        FILE *stream;
        Forward *forward;
    };
    int fd;
    bool failed;
} Output;

static void fail(Output *out, int error) {
    out->failed = true;
    errno = error;
}

static void flush(Output *out) {
    if (!out->used || out->failed)
        return;
    if (out->mode == STREAM) {
        if (fwrite(out->buf, 1, out->used, out->stream) != out->used)
            out->failed = true;
    } else if (out->mode == FORWARD) {
        Forward *f = out->forward;
        out->failed = !f->send(f->ctx, out->buf, out->used);
    } else {
        size_t pos = 0;
        while (pos < out->used) {
            ssize_t n = write(out->fd, out->buf + pos, out->used - pos);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0) {
                out->failed = true;
                break;
            }
            pos += (size_t)n;
        }
    }
    out->used = 0;
}

/* A NULL source means fill. Count padding in constant time on truncation. */
static void emit(Output *out, const char *src, int fill, size_t n) {
    if (!n || out->failed)
        return;
    if (n > INT_MAX - out->total) {
        fail(out, EOVERFLOW);
        return;
    }
    out->total += n;
    if (out->mode == GROW && out->total > out->cap) {
        size_t cap = out->cap ? out->cap : 64;
        while (cap < out->total)
            cap *= 2;
        char *buf = realloc(out->buf, cap + 1);
        if (!buf) {
            fail(out, ENOMEM);
            return;
        }
        out->buf = buf;
        out->cap = cap;
    }
    while (n && !out->failed) {
        size_t take = out->cap - out->used;
        if (take > n)
            take = n;
        if (take) {
            if (src) {
                memcpy(out->buf + out->used, src, take);
                src += take;
            } else {
                memset(out->buf + out->used, fill, take);
            }
            out->used += take;
            n -= take;
        }
        if (!n || out->mode == FIXED)
            return;
        flush(out);
    }
}

static void pad(Output *out, char c, long count) {
    if (count > 0)
        emit(out, NULL, c, (size_t)count);
}

enum { NORMAL, BYTE, SHORT, LONG, LLONG, EXTENDED };

typedef struct {
    bool left, plus, space, alt, zero;
    int width, precision, length;
    char spec;
} Format;

static int number(const char **p) {
    int n = 0;
    while (**p >= '0' && **p <= '9') {
        int d = *(*p)++ - '0';
        if (n > (INT_MAX - d) / 10)
            return -1;
        n = n * 10 + d;
    }
    return n;
}

static const char *parse_format(const char *p, Format *f, va_list ap) {
    for (;;) {
        if (*p == '-') f->left = true;
        else if (*p == '+') f->plus = true;
        else if (*p == ' ') f->space = true;
        else if (*p == '#') f->alt = true;
        else if (*p == '0') f->zero = true;
        else if (*p != '\'') break; /* No grouping in the C locale. */
        p++;
    }
    if (*p == '*') {
        p++;
        int width = va_arg(ap, int);
        if (width == INT_MIN)
            return NULL;
        if (width < 0) {
            f->left = true;
            width = -width;
        }
        f->width = width;
    } else if (*p >= '1' && *p <= '9') {
        f->width = number(&p);
        if (f->width < 0)
            return NULL;
    }
    f->precision = -1;
    if (*p == '.') {
        p++;
        if (*p == '*') {
            p++;
            int prec = va_arg(ap, int);
            if (prec >= 0)
                f->precision = prec;
        } else {
            f->precision = number(&p);
            if (f->precision < 0)
                return NULL;
        }
    }
    if (*p == 'h') {
        p++;
        f->length = SHORT;
        if (*p == 'h') {
            p++;
            f->length = BYTE;
        }
    } else if (*p == 'l') {
        p++;
        f->length = LONG;
        if (*p == 'l') {
            p++;
            f->length = LLONG;
        }
    } else if (*p == 'z' || *p == 't' || *p == 'j' || *p == 'Z') {
        p++;
        f->length = LONG;
    } else if (*p == 'L' || *p == 'q') {
        p++;
        f->length = EXTENDED;
    }
    f->spec = *p;
    return p + 1;
}

static void text(Output *out, Format *f, const char *s, size_t n) {
    long extra = f->width - (long)n;
    if (!f->left && extra > 0)
        pad(out, ' ', extra);
    emit(out, s, 0, n);
    if (f->left && extra > 0)
        pad(out, ' ', extra);
}

static char sign_char(Format *f, bool negative) {
    return negative ? '-' : f->plus ? '+' : f->space ? ' ' : 0;
}

/* Emit left padding before the sign, or zero padding after the prefix. */
static long prefix(Output *out, Format *f, char sign, char radix, long len) {
    long extra = f->width - len - (sign != 0) - (radix ? 2 : 0);
    if (!f->left && !f->zero)
        pad(out, ' ', extra);
    if (sign)
        emit(out, &sign, 0, 1);
    if (radix) {
        char marker[2] = {'0', radix};
        emit(out, marker, 0, 2);
    }
    if (!f->left && f->zero)
        pad(out, '0', extra);
    return f->left ? extra : 0;
}

static long signed_arg(va_list ap, int length) {
    switch (length) {
    case BYTE: return (signed char)va_arg(ap, int);
    case SHORT: return (short)va_arg(ap, int);
    case LONG: return va_arg(ap, long);
    case LLONG: case EXTENDED: return va_arg(ap, long long);
    default: return va_arg(ap, int);
    }
}

static unsigned long unsigned_arg(va_list ap, int length) {
    switch (length) {
    case BYTE: return (unsigned char)va_arg(ap, int);
    case SHORT: return (unsigned short)va_arg(ap, int);
    case LONG: return va_arg(ap, unsigned long);
    case LLONG: case EXTENDED: return va_arg(ap, unsigned long long);
    default: return va_arg(ap, unsigned int);
    }
}

static const char lower[] = "0123456789abcdef";
static const char upper[] = "0123456789ABCDEF";

/* Two digits per division, particularly useful in a self-hosted build. */
static char *decimal_back(char *end, unsigned long v) {
    static const char pairs[] =
        "0001020304050607080910111213141516171819"
        "2021222324252627282930313233343536373839"
        "4041424344454647484950515253545556575859"
        "6061626364656667686970717273747576777879"
        "8081828384858687888990919293949596979899";
    while (v >= 100) {
        unsigned long q = v / 100;
        unsigned offset = (unsigned)(v - q * 100) * 2;
        *--end = pairs[offset + 1];
        *--end = pairs[offset];
        v = q;
    }
    if (v < 10) {
        *--end = (char)('0' + v);
    } else {
        *--end = pairs[2 * v + 1];
        *--end = pairs[2 * v];
    }
    return end;
}

static void integer(Output *out, Format *f, va_list ap) {
    char spec = f->spec, sign = 0, radix = 0;
    unsigned long v;
    if (spec == 'd' || spec == 'i') {
        long val = signed_arg(ap, f->length);
        sign = sign_char(f, val < 0);
        v = val < 0 ? 0UL - (unsigned long)val : (unsigned long)val;
    } else if (spec == 'p') {
        v = (uintptr_t)va_arg(ap, void *);
        if (!v) {
            text(out, f, "(nil)", 5);
            return;
        }
        spec = 'x';
        f->alt = true;
        sign = sign_char(f, false);
    } else {
        v = unsigned_arg(ap, f->length);
    }

    char buf[64];
    char *end = buf + sizeof(buf);
    char *s = end;
    int bits = spec == 'o' ? 3 : spec == 'x' || spec == 'X' ? 4 :
               spec == 'b' || spec == 'B' ? 1 : 0;
    if (v && f->alt && bits && bits != 3)
        radix = spec;
    if (!v && f->precision == 0) {
        /* No digits except for the alternate octal prefix handled below. */
    } else if (bits) {
        const char *digits = spec == 'X' ? upper : lower;
        do {
            *--s = digits[v & ((1U << bits) - 1)];
            v >>= bits;
        } while (v);
    } else {
        s = decimal_back(end, v);
    }
    int n = (int)(end - s);
    int prec = f->precision;
    if (prec >= 0)
        f->zero = false;
    if (spec == 'o' && f->alt && (n == 0 || *s != '0') && prec <= n)
        prec = n + 1;
    long right = sign || radix || f->width
               ? prefix(out, f, sign, radix, prec > n ? prec : n) : 0;
    if (prec > n)
        pad(out, '0', prec - n);
    emit(out, s, 0, (size_t)n);
    if (right > 0)
        pad(out, ' ', right);
}

/* The standalone runtime uses UTF-8 for wide character conversions. */
static int utf8(unsigned cp, char *s) {
    if (cp < 128) {
        s[0] = (char)cp;
        return 1;
    }
    if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
        return -1;
    int n = cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    for (int i = n - 1; i > 0; i--) {
        s[i] = (char)(0x80 | (cp & 63));
        cp >>= 6;
    }
    s[0] = (char)((n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0) | cp);
    return n;
}

static void wide_string(Output *out, Format *f, const wchar_t *s) {
    char bytes[4];
    long limit = f->precision >= 0 ? f->precision : LONG_MAX;
    long size = 0;
    const wchar_t *end = s;
    while (size < limit && *end) {
        int n = utf8((unsigned)*end, bytes);
        if (n < 0) {
            fail(out, EILSEQ);
            return;
        }
        if (size + n > limit)
            break;
        size += n;
        end++;
    }
    if (!f->left)
        pad(out, ' ', f->width - size);
    while (s < end && !out->failed) {
        int n = utf8((unsigned)*s++, bytes);
        emit(out, bytes, 0, (size_t)n);
    }
    if (f->left)
        pad(out, ' ', f->width - size);
}

/* Raw significand and power of two of a binary64 or x87 value. */
typedef struct {
    uint64_t mant;
    int exp;
    bool extended, negative, special, nan;
} Binary;

static Binary get_float(va_list ap, bool extended) {
    Binary b = {0};
    b.extended = extended;
    if (extended) {
        long double x = va_arg(ap, long double);
        uint16_t se;
        memcpy(&b.mant, &x, 8);
        memcpy(&se, (const char *)&x + 8, 2);
        int e = se & 0x7fff;
        b.negative = se >> 15;
        b.exp = (e ? e : 1) - 16383 - 63;
        b.special = e == 0x7fff;
        b.nan = b.special && b.mant != (1UL << 63);
    } else {
        double x = va_arg(ap, double);
        uint64_t bits;
        memcpy(&bits, &x, 8);
        int e = (int)((bits >> 52) & 2047);
        b.negative = bits >> 63;
        b.exp = (e ? e : 1) - 1023 - 52;
        b.mant = bits & ((1UL << 52) - 1);
        b.special = e == 2047;
        b.nan = b.special && b.mant;
        if (e)
            b.mant |= 1UL << 52;
    }
    return b;
}

/* Decimal digits of m * 2^e. For negative e use m * 5^-e * 10^e.
   64 significant bits and e >= -16445 give fewer than 11520 digits. */
#define DEC_PLACES 11520
#define BASE 1000000000U
static int decimal(Binary *b, uint32_t *work, int *point) {
    char *digits = (char *)work;
    uint64_t m = b->mant;
    int e = b->exp;
    if (!m) {
        digits[0] = '0';
        *point = 1;
        return 1;
    }
    while (e < 0 && !(m & 1)) {
        m >>= 1;
        e++;
    }
    /* Build limbs from the far end of the output buffer. When converting
       back to text below, every unread limb needs only four bytes of the
       nine bytes still reserved for its decimal digits. */
    uint32_t *end = work + DEC_PLACES / sizeof(uint32_t);
    uint32_t *words = end;
    while (m) {
        *--words = (uint32_t)(m % BASE);
        m /= BASE;
    }

    int scale = e < 0 ? e : 0;
    while (e) {
        /* Each factor fits in a single base-10^9 limb. */
        uint32_t factor;
        if (e > 0) {
            int k = e < 29 ? e : 29;
            factor = 1U << k;
            e -= k;
        } else if (e <= -12) {
            factor = 244140625U;
            e += 12;
        } else {
            factor = 1;
            while (e < 0) {
                factor *= 5;
                e++;
            }
        }
        uint64_t carry = 0;
        for (uint32_t *p = end; p > words;) {
            uint64_t v = (uint64_t)*--p * factor + carry;
            carry = v / BASE;
            *p = (uint32_t)(v - carry * BASE);
        }
        if (carry)
            *--words = (uint32_t)carry;
    }
    char most[9];
    char *first = decimal_back(most + 9, *words++);
    int len = (int)(most + 9 - first);
    memcpy(digits, first, (size_t)len);
    while (words < end) {
        char *p = decimal_back(digits + len + 9, *words++);
        while (p > digits + len)
            *--p = '0';
        len += 9;
    }
    *point = len + scale;
    return len;
}

/* Round once at the requested place, with exact halfway cases going to
   the even last digit. All digits outside the returned span are zero. */
static int rounded(char *s, int n, long keep, int *point) {
    if (keep < 0) {
        n = 0;
    } else if (keep < n) {
        bool up = s[keep] > '5';
        if (s[keep] == '5') {
            up = keep > 0 && (s[keep - 1] - '0') % 2;
            for (long i = keep + 1; i < n && !up; i++)
                up = s[i] != '0';
        }
        n = (int)keep;
        if (up) {
            while (n && s[n - 1] == '9')
                n--;
            if (n) {
                s[n - 1]++;
            } else {
                (*point)++;
                s[0] = '1';
                n = 1;
            }
        }
    }
    if (!n) {
        s[0] = '0';
        *point = 1;
        return 1;
    }
    while (n > 1 && s[n - 1] == '0')
        n--;
    return n;
}

static int hex_digits(Binary *b, const char *alphabet, int precision,
                      char *digits, int *exp) {
    int places = b->extended ? 15 : 13;
    uint64_t m = b->mant;
    *exp = m ? b->exp + 4 * places : 0;
    if (precision >= 0 && precision < places) {
        int drop = 4 * (places - precision);
        uint64_t half = 1UL << (drop - 1);
        uint64_t remainder = m & ((half << 1) - 1);
        m >>= drop;
        if (remainder > half || (remainder == half && (m & 1)))
            m++;
        if (m >> (4 * (precision + 1))) {
            m >>= 4;
            *exp += 4;
        }
        places = precision;
    }
    for (int i = places; i >= 0; i--) {
        digits[i] = alphabet[m & 15];
        m >>= 4;
    }
    while (places && digits[places] == '0')
        places--;
    return places + 1;
}

static int exponent(char *dest, char letter, int e, int min_digits) {
    char rev[8];
    int n = 0;
    dest[0] = letter;
    dest[1] = e < 0 ? '-' : '+';
    if (e < 0)
        e = -e;
    do {
        rev[n++] = (char)('0' + e % 10);
        e /= 10;
    } while (e || n < min_digits);
    for (int i = 0; i < n; i++)
        dest[2 + i] = rev[n - i - 1];
    return n + 2;
}

static void floating(Output *out, Format *f, va_list ap) {
    Binary b = get_float(ap, f->length == EXTENDED);
    char sign = sign_char(f, b.negative);
    bool caps = f->spec >= 'A' && f->spec <= 'Z';
    if (b.special) {
        f->zero = false;
        const char *s = b.nan ? (caps ? "NAN" : "nan") : (caps ? "INF" : "inf");
        long right = prefix(out, f, sign, 0, 3);
        emit(out, s, 0, 3);
        pad(out, ' ', right);
        return;
    }

    uint32_t work[DEC_PLACES / sizeof(uint32_t)];
    char *digits = (char *)work;
    char suffix[10];
    int n, point, tail = 0;
    char radix = 0;
    char spec = (char)(f->spec | 32);
    long places = f->precision;
    if (spec == 'a') {
        int e;
        radix = caps ? 'X' : 'x';
        n = hex_digits(&b, caps ? upper : lower, f->precision, digits, &e);
        point = 1;
        if (places < 0)
            places = n - 1;
        tail = exponent(suffix, caps ? 'P' : 'p', e, 1);
    } else {
        if (places < 0)
            places = 6;
        if (spec == 'g' && !places)
            places = 1;
        n = decimal(&b, work, &point);
        long keep = places + (spec == 'f' ? point : spec == 'e' ? 1 : 0);
        n = rounded(digits, n, keep, &point);
        int e = point - 1;
        if (spec == 'e' || (spec == 'g' && (e < -4 || e >= places))) {
            tail = exponent(suffix, caps ? 'E' : 'e', e, 2);
            point = 1;
        }
        if (spec == 'g') {
            places -= point;
            if (!f->alt && places > n - point)
                places = n > point ? n - point : 0;
        }
    }

    long dot = places || f->alt;
    long length = (point > 0 ? point : 1) + dot + places + tail;
    long right = prefix(out, f, sign, radix, length);
    if (point <= 0) {
        emit(out, "0", 0, 1);
    } else {
        emit(out, digits, 0, (size_t)(point < n ? point : n));
        pad(out, '0', point - n);
    }
    if (dot)
        emit(out, ".", 0, 1);
    if (point < 0) {
        long lead = places < -point ? places : -point;
        pad(out, '0', lead);
        places -= lead;
        point = 0;
    }
    if (places > 0 && point < n) {
        int take = places < n - point ? (int)places : n - point;
        emit(out, digits + point, 0, (size_t)take);
        places -= take;
    }
    pad(out, '0', places);
    emit(out, suffix, 0, (size_t)tail);
    pad(out, ' ', right);
}

static void save_count(va_list ap, int length, size_t n) {
    switch (length) {
    case BYTE: *va_arg(ap, signed char *) = (signed char)n; break;
    case SHORT: *va_arg(ap, short *) = (short)n; break;
    case LONG: *va_arg(ap, long *) = (long)n; break;
    case LLONG: case EXTENDED: *va_arg(ap, long long *) = (long long)n; break;
    default: *va_arg(ap, int *) = (int)n; break;
    }
}

/* Parse one directive from the wide formatter. Numeric output in the
   standalone locale is ASCII. Forward it in bounded chunks, even for
   very large precision. The callback keeps byte-only links independent
   of the wide formatting and UTF-8 stream code. Text fields are returned
   to the caller with their signed width and wide-character precision. */
int __haya_wfield(const char *spec, va_list *ap, size_t count,
                   bool (*send)(void *, const char *, size_t), void *ctx,
                   int *width, int *precision) {
    Format f = {0};
    const char *end = parse_format(spec, &f, *ap);
    if (!end) {
        errno = EOVERFLOW;
        return -1;
    }
    if (!f.spec || *end) {
        errno = EINVAL;
        return -1;
    }
    if (f.spec == 'n') {
        save_count(*ap, f.length, count);
        return 0;
    }
    if (strchr("sScCm", f.spec)) {
        *width = f.left ? -f.width : f.width;
        *precision = f.precision;
        if (f.length == LONG && (f.spec == 's' || f.spec == 'c'))
            return f.spec == 's' ? 'S' : 'C';
        return f.spec;
    }

    char buf[256];
    Forward forward = {send, ctx};
    Output out = {0};
    out.mode = FORWARD;
    out.buf = buf;
    out.cap = sizeof(buf);
    out.forward = &forward;
    if (strchr("diuoxXpbB", f.spec))
        integer(&out, &f, *ap);
    else if (strchr("aAfFeEgG", f.spec))
        floating(&out, &f, *ap);
    else {
        errno = EINVAL;
        return -1;
    }
    flush(&out);
    return out.failed ? -1 : 0;
}

static int format(Output *out, const char *p, va_list ap) {
    int saved_errno = errno;
    while (!out->failed && *p) {
        const char *start = p;
        while (*p && *p != '%')
            p++;
        if (p != start)
            emit(out, start, 0, (size_t)(p - start));
        if (!*p || out->failed)
            break;
        p++;
        if (*p == '%') {
            emit(out, p++, 0, 1);
            continue;
        }
        Format f = {0};
        p = parse_format(p, &f, ap);
        if (!p) {
            fail(out, EOVERFLOW);
            break;
        }
        switch (f.spec) {
        case 'd': case 'i': case 'u': case 'o': case 'x': case 'X':
        case 'p': case 'b': case 'B':
            integer(out, &f, ap);
            break;
        case 'a': case 'A': case 'f': case 'F': case 'e': case 'E':
        case 'g': case 'G':
            floating(out, &f, ap);
            break;
        case 'n':
            save_count(ap, f.length, out->total);
            break;
        case 'c': case 'C': {
            char bytes[4];
            int n = 1;
            if (f.length == LONG || f.spec == 'C')
                n = utf8(va_arg(ap, wint_t), bytes);
            else
                bytes[0] = (char)va_arg(ap, int);
            if (n < 0)
                fail(out, EILSEQ);
            else
                text(out, &f, bytes, (size_t)n);
            break;
        }
        case 's': case 'S': case 'm': {
            const char *s;
            if (f.spec == 'm') {
                s = strerror(saved_errno);
            } else if (f.length == LONG || f.spec == 'S') {
                const wchar_t *w = va_arg(ap, const wchar_t *);
                if (w) {
                    wide_string(out, &f, w);
                    break;
                }
                s = NULL;
            } else {
                s = va_arg(ap, const char *);
            }
            if (!s)
                s = f.precision >= 0 && f.precision < 6 ? "" : "(null)";
            size_t len = f.precision < 0 ? strlen(s) : strnlen(s, (size_t)f.precision);
            if (f.width)
                text(out, &f, s, len);
            else
                emit(out, s, 0, len);
            break;
        }
        default:
            fail(out, EINVAL);
            break;
        }
    }
    if (out->mode == STREAM || out->mode == DESCRIPTOR)
        flush(out);
    return out->failed ? -1 : (int)out->total;
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap) {
    Output out = {0};
    out.buf = buf;
    out.cap = size ? size - 1 : 0;
    int n = format(&out, fmt, ap);
    if (size)
        buf[out.used] = 0;
    return n;
}

int snprintf(char *buf, size_t size, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

int vsprintf(char *buf, const char *fmt, va_list ap) {
    return vsnprintf(buf, INT_MAX + 1UL, fmt, ap);
}

int sprintf(char *buf, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsprintf(buf, fmt, ap);
    va_end(ap);
    return n;
}

int vfprintf(FILE *stream, const char *fmt, va_list ap) {
    if (fwide(stream, -1) > 0)
        return -1;
    char buf[512];
    Output out = {0};
    out.mode = STREAM;
    out.buf = buf;
    out.cap = sizeof(buf);
    out.stream = stream;
    return format(&out, fmt, ap);
}

int fprintf(FILE *stream, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(stream, fmt, ap);
    va_end(ap);
    return n;
}

int vprintf(const char *fmt, va_list ap) {
    return vfprintf(stdout, fmt, ap);
}

int printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return n;
}

int vdprintf(int fd, const char *fmt, va_list ap) {
    char buf[512];
    Output out = {0};
    out.mode = DESCRIPTOR;
    out.buf = buf;
    out.cap = sizeof(buf);
    out.fd = fd;
    return format(&out, fmt, ap);
}

int dprintf(int fd, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vdprintf(fd, fmt, ap);
    va_end(ap);
    return n;
}

int vasprintf(char **result, const char *fmt, va_list ap) {
    Output out = {0};
    out.mode = GROW;
    int n = format(&out, fmt, ap);
    if (n < 0) {
        free(out.buf);
        *result = NULL;
        return -1;
    }
    if (!out.buf) {
        out.buf = malloc(1);
        if (!out.buf) {
            *result = NULL;
            return -1;
        }
    }
    out.buf[n] = 0;
    *result = out.buf;
    return n;
}

int asprintf(char **result, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vasprintf(result, fmt, ap);
    va_end(ap);
    return n;
}
