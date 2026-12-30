/* Wide input fields and %n count wide characters, including when the
   destination receives a variable number of UTF-8 bytes per character. */
#include <stdarg.h>
#include <stdio.h>
#include <wchar.h>
#include <wctype.h>

enum { EMPTY = -2 };
typedef struct {
    FILE *file;
    const wchar_t *text;
    size_t count, limit;
    int look;
} Scan;

static int peek(Scan *s) {
    if (s->count == s->limit)
        return EOF;
    if (s->look == EMPTY) {
        if (s->file)
            s->look = (int)fgetwc(s->file);
        else
            s->look = s->text[s->count] ? s->text[s->count] : EOF;
    }
    return s->look;
}

static void take(Scan *s) {
    s->count++;
    s->look = EMPTY;
}

typedef wchar_t FormatChar;
#include "scan_numeric.h"

static void spaces(Scan *s) {
    while (iswspace(peek(s)))
        take(s);
}

static int text_field(Scan *s, int spec, const wchar_t **fmt, bool wide,
                      bool skip, va_list ap) {
    const wchar_t *set = *fmt, *end = NULL;
    if (spec == '[') {
        const wchar_t *p = set + (*set == '^');
        end = wcschr(p + (*p == ']'), ']');
        if (!end)
            return 0;
        *fmt = end + 1;
    }
    wchar_t *ws = !skip && wide ? va_arg(ap, wchar_t *) : NULL;
    char *bytes = !skip && !wide ? va_arg(ap, char *) : NULL;
    mbstate_t state = {0};
    size_t first = s->count;
    for (;;) {
        int c = peek(s);
        if (c == EOF || (spec == 's' && iswspace(c)) ||
            (spec == '[' && !scan_in_set(set, end, c)))
            break;
        if (ws)
            *ws++ = c;
        else if (bytes) {
            size_t n = wcrtomb(bytes, c, &state);
            if (n == (size_t)-1)
                return -1;
            bytes += n;
        }
        take(s);
    }
    if (spec == 'c')
        return s->count == s->limit ? 1 : -1;
    if (s->count == first)
        return 0;
    if (ws) *ws = 0;
    if (bytes) *bytes = 0;
    return 1;
}

static int scan(Scan *s, const wchar_t *fmt, va_list ap) {
    int assigned = 0, status = 1;
    s->look = EMPTY;
    while (*fmt) {
        s->limit = SIZE_MAX;
        if (iswspace(*fmt)) {
            do fmt++; while (iswspace(*fmt));
            spaces(s);
            continue;
        }
        if (*fmt != '%' || fmt[1] == '%') {
            if (*fmt == '%') fmt++;
            int c = peek(s);
            if (c != *fmt++) {
                status = c == EOF ? -1 : 0;
                break;
            }
            take(s);
            continue;
        }

        fmt++;
        bool skip = *fmt == '*';
        fmt += skip;
        size_t width = 0;
        while (*fmt >= '0' && *fmt <= '9') {
            unsigned d = *fmt++ - '0';
            width = width > (SIZE_MAX - d) / 10 ? SIZE_MAX : width * 10 + d;
        }
        enum Length len = length(&fmt);
        int spec = *fmt++;
        if (!spec || (unsigned)spec >= 128)
            break;
        if (spec == 'n') {
            if (!skip) put_integer(ap, len, false, s->count);
            continue;
        }
        if (spec == 'S' || spec == 'C') {
            spec = tolower(spec);
            len = LONG_LEN;
        }
        if (spec != 'c' && spec != '[')
            spaces(s);
        if (!width && spec == 'c')
            width = 1;
        if (width && width <= SIZE_MAX - s->count)
            s->limit = s->count + width;
        if (peek(s) == EOF) {
            status = -1;
            break;
        }

        if (spec == 's' || spec == 'c' || spec == '[') {
            status = text_field(s, spec, &fmt, len == LONG_LEN, skip, ap);
        } else if (strchr("diuoxXp", spec)) {
            uint64_t value;
            status = read_integer(s, spec, &value);
            if (status && !skip) {
                if (spec == 'p')
                    *va_arg(ap, void **) = (void *)(uintptr_t)value;
                else
                    put_integer(ap, len, spec != 'd' && spec != 'i', value);
            }
        } else if (strchr("aAeEfFgG", spec)) {
            status = floating_field(s, len, skip, ap);
        } else {
            break;
        }
        if (status <= 0)
            break;
        if (!skip) assigned++;
    }
    /* Numeric conversion uses one-character lookahead. The stream must
       still contain the first character after the last accepted item. */
    if (s->file && s->look >= 0)
        ungetwc(s->look, s->file);
    return status < 0 && !assigned ? EOF : assigned;
}

int vfwscanf(FILE *f, const wchar_t *fmt, va_list ap) {
    if (fwide(f, 1) < 0)
        return EOF;
    Scan s = { .file = f };
    return scan(&s, fmt, ap);
}

int vswscanf(const wchar_t *str, const wchar_t *fmt, va_list ap) {
    Scan s = { .text = str };
    return scan(&s, fmt, ap);
}

int vwscanf(const wchar_t *fmt, va_list ap) {
    return vfwscanf(stdin, fmt, ap);
}

int fwscanf(FILE *f, const wchar_t *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vfwscanf(f, fmt, ap);
    va_end(ap);
    return n;
}

int swscanf(const wchar_t *str, const wchar_t *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vswscanf(str, fmt, ap);
    va_end(ap);
    return n;
}

int wscanf(const wchar_t *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vwscanf(fmt, ap);
    va_end(ap);
    return n;
}
