#ifndef HAYA_SCAN_NUMERIC_H
#define HAYA_SCAN_NUMERIC_H

/* Common conversion code for narrow and wide input. Each scanner supplies
   Scan, FormatChar, peek(s) and take(s); s->look holds the last character peeked.
   Only ASCII characters can form numbers in the runtime's UTF-8 locale. */
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum Length { ORDINARY, CHAR_LEN, SHORT_LEN, LONG_LEN, LONG_LONG_LEN, EXTENDED };

static enum Length length(const FormatChar **fmt) {
    const FormatChar *p = *fmt;
    enum Length len = ORDINARY;
    if (*p == 'h') {
        len = *++p == 'h' ? CHAR_LEN : SHORT_LEN;
        if (len == CHAR_LEN)
            p++;
    } else if (*p == 'l') {
        len = *++p == 'l' ? LONG_LONG_LEN : LONG_LEN;
        if (len == LONG_LONG_LEN)
            p++;
    } else if (*p == 'j' || *p == 'z' || *p == 't') {
        /* On LP64 intmax_t, ssize_t and ptrdiff_t are all long. */
        len = LONG_LEN;
        p++;
    } else if (*p == 'L') {
        len = EXTENDED;
        p++;
    }
    *fmt = p;
    return len;
}

/* Check ranges directly in the format. A fixed 256-element table would
   lose the distinction between Unicode scalars with the same low byte. */
static bool scan_in_set(const wchar_t *begin, const wchar_t *end, int c) {
    bool invert = *begin == '^';
    begin += invert;
    for (const wchar_t *p = begin; p < end; p++) {
        if (*p == '-' && p > begin && p + 1 < end && p[-1] <= p[1]) {
            if (p[-1] <= c && c <= p[1])
                return !invert;
        } else if (*p == c)
            return !invert;
    }
    return invert;
}

static void put_integer(va_list ap, enum Length len, bool uns, uint64_t v) {
#define PUT(T) do { *va_arg(ap, T *) = (T)v; } while (0)
    if (uns) {
        if (len == CHAR_LEN) PUT(unsigned char);
        else if (len == SHORT_LEN) PUT(unsigned short);
        else if (len == LONG_LEN) PUT(unsigned long);
        else if (len == LONG_LONG_LEN) PUT(unsigned long long);
        else PUT(unsigned int);
    } else {
        if (len == CHAR_LEN) PUT(signed char);
        else if (len == SHORT_LEN) PUT(short);
        else if (len == LONG_LEN) PUT(long);
        else if (len == LONG_LONG_LEN) PUT(long long);
        else PUT(int);
    }
#undef PUT
}

static bool read_integer(Scan *s, int spec, uint64_t *out) {
    if (spec == 'p' && peek(s) == '(') {
        for (const char *p = "(nil)"; *p; p++) {
            if ((unsigned)peek(s) >= 128 || tolower(s->look) != *p)
                return false;
            take(s);
        }
        *out = 0;
        return true;
    }

    bool negative = peek(s) == '-';
    if (negative || peek(s) == '+')
        take(s);
    unsigned base = spec == 'o' ? 8 : spec == 'i' ? 0 :
                    spec == 'd' || spec == 'u' ? 10 : 16;
    bool any = false;
    if ((!base || base == 16) && peek(s) == '0') {
        take(s);
        if (peek(s) == 'x' || peek(s) == 'X') {
            take(s);
            base = 16;
        } else {
            any = true;
            if (!base)
                base = 8;
        }
    }
    if (!base)
        base = 10;
    uint64_t v = 0;
    for (;;) {
        int c = peek(s);
        unsigned d = (unsigned)c - '0';
        if (d >= 10) {
            d = ((unsigned)c | 32) - 'a';
            if (d >= 6)
                break;
            d += 10;
        }
        if (d >= base)
            break;
        any = true;
        v = v * base + d;
        take(s);
    }
    *out = negative ? 0 - v : v;
    return any;
}

/* Collect just the floating input item for the runtime's strto* routines.
   The short case uses no heap space. */
typedef struct {
    char local[96];
    char *p;
    size_t n, cap;
} Number;

static bool append_digit(Scan *s, Number *num) {
    /* Leave room for punctuation, an exponent marker, sign and NUL. */
    if (num->n + 8 >= num->cap) {
        if (num->cap > SIZE_MAX / 2) {
            errno = EOVERFLOW;
            return false;
        }
        char *p = malloc(num->cap * 2);
        if (!p)
            return false;
        memcpy(p, num->p, num->n);
        if (num->p != num->local)
            free(num->p);
        num->p = p;
        num->cap *= 2;
    }
    num->p[num->n++] = (char)s->look;
    take(s);
    return true;
}

static bool digit_run(Scan *s, Number *num, bool hex) {
    while ((unsigned)peek(s) < 128 && (hex ? isxdigit(s->look) : isdigit(s->look)))
        if (!append_digit(s, num))
            return false;
    return true;
}

static bool match(Scan *s, Number *num, int c) {
    if ((unsigned)peek(s) >= 128 || tolower(s->look) != c)
        return false;
    num->p[num->n++] = (char)c;
    take(s);
    return true;
}

static bool word(Scan *s, Number *num, const char *p) {
    while (*p)
        if (!match(s, num, *p++))
            return false;
    return true;
}

static int read_float(Scan *s, Number *num) {
    if (!match(s, num, '-'))
        match(s, num, '+');
    if (match(s, num, 'i')) {
        if (!word(s, num, "nf"))
            return 0;
        return !match(s, num, 'i') || word(s, num, "nity");
    }
    if (match(s, num, 'n')) {
        if (!word(s, num, "an"))
            return 0;
        if (!match(s, num, '('))
            return 1;
        while ((unsigned)peek(s) < 128 && (isalnum(s->look) || s->look == '_'))
            if (!append_digit(s, num))
                return -1;
        return match(s, num, ')');
    }

    size_t first = num->n;
    bool hex = match(s, num, '0') && match(s, num, 'x');
    if (hex)
        first = num->n;
    if (!digit_run(s, num, hex))
        return -1;
    if (match(s, num, '.')) {
        first++;
        if (!digit_run(s, num, hex))
            return -1;
    }
    if (num->n == first)
        return 0;
    if (match(s, num, hex ? 'p' : 'e')) {
        if (!match(s, num, '-'))
            match(s, num, '+');
        if ((unsigned)peek(s) >= 128 || !isdigit(s->look))
            return 0;
        if (!digit_run(s, num, false))
            return -1;
    }
    return 1;
}

static int floating_field(Scan *s, enum Length len, bool skip, va_list ap) {
    Number num;
    num.p = num.local;
    num.n = 0;
    num.cap = sizeof num.local;
    int status = read_float(s, &num);
    if (status > 0 && !skip) {
        num.p[num.n] = 0;
        if (len == EXTENDED)
            *va_arg(ap, long double *) = strtold(num.p, NULL);
        else if (len == LONG_LEN)
            *va_arg(ap, double *) = strtod(num.p, NULL);
        else
            *va_arg(ap, float *) = strtof(num.p, NULL);
    }
    if (num.p != num.local)
        free(num.p);
    return status;
}

#endif
