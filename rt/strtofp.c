/* C-locale strto* for the standalone runtime. The parser differs from the
   compiler's grammar: stop at the first unconsumed byte, permit integers
   and special values, and leave incomplete exponents for the caller. */
#include <errno.h>
#include <stdlib.h>

#include "../src/fpconvert.h"

static bool digit(char c) {
    return c >= '0' && c <= '9';
}

static bool valid_digit(char c, bool hex) {
    return digit(c) || (hex && (unsigned)(c | 32) - 'a' < 6);
}

static bool starts_with(const char *s, const char *lower) {
    while (*lower)
        if ((*s++ | 32) != *lower++)
            return false;
    return true;
}

/* Numeric NaN payloads use the low significand bits. A nonnumeric name
   selects the canonical quiet NaN without changing errno. */
static uint64_t payload(const char *start, const char *end) {
    unsigned radix = 10;
    if (start != end && *start == '0') {
        radix = 8;
        if (end - start >= 2 && (start[1] | 32) == 'x') {
            start += 2;
            radix = 16;
        }
    }
    uint64_t value = 0;
    for (const char *p = start; p != end; p++) {
        unsigned d = fp_value_of(*p);
        if (d >= radix)
            return 0;
        value = value * radix + d;
    }
    return value;
}

static long double parse_fp(const char *input, char **end, int kind) {
    const char *p = input;
    while (*p == ' ' || (*p >= '\t' && *p <= '\r'))
        p++;
    bool negative = *p == '-';
    if (negative || *p == '+')
        p++;

    FpValue v;
    if (starts_with(p, "inf")) {
        p += 3;
        if (starts_with(p, "inity"))
            p += 5;
        fp_store(&v, 1ULL << 63, 0x7fff);
    } else if (starts_with(p, "nan")) {
        p += 3;
        uint64_t bits = 0;
        if (*p == '(') {
            const char *name = p + 1;
            const char *q = name;
            while (digit(*q) || *q == '_' || (unsigned)(*q | 32) - 'a' < 26)
                q++;
            if (*q == ')') {
                bits = payload(name, q);
                p = q + 1;
            }
        }
        bits <<= 64 - fp_formats[kind].bits;
        fp_store(&v, (3ULL << 62) | bits, 0x7fff);
    } else {
        const char *start = p;
        bool hex = p[0] == '0' && (p[1] | 32) == 'x' &&
                   (valid_digit(p[2], true) || (p[2] == '.' && valid_digit(p[3], true)));
        if (hex)
            p += 2;
        const char *a = p;
        while (valid_digit(*p, hex))
            p++;
        bool any = p != a;
        if (*p == '.') {
            a = ++p;
            while (valid_digit(*p, hex))
                p++;
            if (p != a)
                any = true;
        }
        if (!any) {
            if (end)
                *end = (char *)input;
            return 0;
        }
        if ((*p | 32) == (hex ? 'p' : 'e')) {
            const char *q = p + 1;
            if (*q == '-' || *q == '+')
                q++;
            if (digit(*q)) {
                do q++; while (digit(*q));
                p = q;
            }
        }
        fp_convert(&v, start, p, hex, kind);
        if (v.status != FP_OK)
            errno = ERANGE;
    }

    if (end)
        *end = (char *)p;
    return negative ? -v.value : v.value;
}

float strtof(const char *s, char **end) {
    return (float)parse_fp(s, end, FP_SINGLE);
}

double strtod(const char *s, char **end) {
    return (double)parse_fp(s, end, FP_DOUBLE);
}

long double strtold(const char *s, char **end) {
    return parse_fp(s, end, FP_EXTENDED);
}

double atof(const char *s) {
    return strtod(s, NULL);
}
