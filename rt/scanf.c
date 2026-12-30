/* Formatted input in the UTF-8 runtime. The same scanner serves files and
   strings. A width boundary never consumes a character from the next field. */
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

enum { EMPTY = -2 };
typedef struct {
    FILE *file;
    const unsigned char *text;
    size_t count, limit;
    int look;
} Scan;

static int peek(Scan *s) {
    if (s->count == s->limit)
        return EOF;
    if (s->look == EMPTY) {
        if (s->file)
            s->look = fgetc(s->file);
        else {
            int c = s->text[s->count];
            s->look = c ? c : EOF;
        }
    }
    return s->look;
}

/* The caller has matched a non-EOF character with peek(). */
static void take(Scan *s) {
    s->look = EMPTY;
    s->count++;
}

static void skip_space(Scan *s) {
    while (isspace(peek(s)))
        take(s);
}

typedef char FormatChar;
#include "scan_numeric.h"

static const char *scan_set(const char *fmt, unsigned char *allowed) {
    const unsigned char *p = (const unsigned char *)fmt;
    bool invert = *p == '^';
    p += invert;
    memset(allowed, invert, 256);
    if (*p == ']')
        allowed[*p++] = !invert;
    while (*p && *p != ']') {
        unsigned a = *p++;
        unsigned b = a;
        if (*p == '-' && p[1] && p[1] != ']' && p[1] >= a) {
            b = p[1];
            p += 2;
        }
        memset(allowed + a, !invert, b - a + 1);
    }
    return *p ? (const char *)(p + 1) : NULL;
}

static int text_field(Scan *s, int spec, const char **fmt, bool skip, va_list ap) {
    unsigned char allowed[256];
    if (spec == '[') {
        *fmt = scan_set(*fmt, allowed);
        if (!*fmt)
            return 0;
    }
    char *str = skip ? NULL : va_arg(ap, char *);
    size_t n = 0;
    for (;;) {
        int c = peek(s);
        if (c == EOF || (spec == 's' && isspace(c)) ||
            (spec == '[' && !allowed[c]))
            break;
        if (str) str[n] = (char)c;
        take(s);
        n++;
    }
    if (spec == 'c' && s->count < s->limit)
        return -1;
    if (n && spec != 'c' && str)
        str[n] = 0;
    return n != 0;
}

/* Field width counts wide characters. The input cursor and %n always
   count bytes. Put back a complete character that ended the field. */
static int wide_input(Scan *s, int spec, size_t width, wchar_t *out,
                      const wchar_t *set, const wchar_t *end) {
    mbstate_t state = {0};
    size_t n = 0;
    while (n < width && peek(s) != EOF) {
        wchar_t wc;
        char bytes[4];
        size_t used = 0;
        for (;;) {
            int c = peek(s);
            if (c == EOF || used == sizeof bytes) {
                errno = EILSEQ;
                return -1;
            }
            bytes[used++] = (char)c;
            take(s);
            size_t status = mbrtowc(&wc, bytes + used - 1, 1, &state);
            if (status == (size_t)-1)
                return -1;
            if (status != (size_t)-2)
                break;
        }
        if ((spec == 's' && iswspace((wint_t)wc)) ||
            (spec == '[' && !scan_in_set(set, end, wc))) {
            s->count -= used;
            if (s->file)
                while (used)
                    if (ungetc((unsigned char)bytes[--used], s->file) == EOF)
                        return -1;
            break;
        }
        if (out)
            out[n] = wc;
        n++;
    }
    if (spec == 'c')
        return n == width ? 1 : -1;
    if (n && out)
        out[n] = 0;
    return n != 0;
}

static int wide_field(Scan *s, int spec, const char **fmt, size_t width,
                      bool skip, va_list ap) {
    wchar_t *out = skip ? NULL : va_arg(ap, wchar_t *);
    if (!width)
        width = SIZE_MAX;
    if (spec != '[')
        return wide_input(s, spec, width, out, NULL, NULL);

    const char *start = *fmt;
    const char *p = start + (*start == '^');
    const char *stop = strchr(p + (*p == ']'), ']');
    if (!stop)
        return 0;
    *fmt = stop + 1;
    /* The number of UTF-8 bytes is an upper bound on the set length. */
    wchar_t local[64], *set = local;
    size_t len = (size_t)(stop - start);
    if (len > sizeof local / sizeof *local) {
        if (len > SIZE_MAX / sizeof *set) {
            errno = EOVERFLOW;
            return -1;
        }
        set = malloc(len * sizeof *set);
        if (!set)
            return -1;
    }
    mbstate_t state = {0};
    size_t n = mbsnrtowcs(set, &start, len, len, &state);
    int status = -1;
    if (n == (size_t)-1 || !mbsinit(&state))
        errno = EILSEQ;
    else
        status = wide_input(s, spec, width, out, set, set + n);
    if (set != local)
        free(set);
    return status;
}

static int scan(Scan *s, const char *fmt, va_list ap) {
    int assigned = 0;
    bool failed_input = false;
    s->look = EMPTY;
    while (*fmt) {
        s->limit = SIZE_MAX;
        if (isspace((unsigned char)*fmt)) {
            do fmt++; while (isspace((unsigned char)*fmt));
            skip_space(s);
            continue;
        }
        if (*fmt != '%' || fmt[1] == '%') {
            if (*fmt == '%')
                fmt++;
            int c = peek(s);
            if (c != (unsigned char)*fmt++) {
                failed_input = c == EOF;
                break;
            }
            take(s);
            continue;
        }
        fmt++;
        bool skip = *fmt == '*';
        fmt += skip;
        size_t width = 0;
        while (isdigit((unsigned char)*fmt)) {
            unsigned digit = (unsigned)(*fmt - '0');
            width = width <= (SIZE_MAX - digit) / 10 ? width * 10 + digit : SIZE_MAX;
            fmt++;
        }
        enum Length len = length(&fmt);
        if (!*fmt)
            break;
        int spec = *fmt++;
        if (spec == 'n') {
            if (!skip)
                put_integer(ap, len, false, s->count);
            continue;
        }
        if (spec == 'S' || spec == 'C') {
            spec = tolower(spec);
            len = LONG_LEN;
        }
        if (spec != 'c' && spec != '[')
            skip_space(s);
        if (!width && spec == 'c')
            width = 1;
        bool text = spec == 'c' || spec == 's' || spec == '[';
        bool wide = text && len == LONG_LEN;
        if (!wide && width && width <= SIZE_MAX - s->count)
            s->limit = s->count + width;
        if (peek(s) == EOF) {
            failed_input = true;
            break;
        }
        int status;
        if (wide) {
            status = wide_field(s, spec, &fmt, width, skip, ap);
        } else if (text) {
            status = text_field(s, spec, &fmt, skip, ap);
        } else if (strchr("diuoxXp", spec)) {
            uint64_t v;
            status = read_integer(s, spec, &v);
            if (status && !skip) {
                if (spec == 'p')
                    *va_arg(ap, void **) = (void *)(uintptr_t)v;
                else
                    put_integer(ap, len, spec != 'i' && spec != 'd', v);
            }
        } else if (strchr("aAeEfFgG", spec)) {
            status = floating_field(s, len, skip, ap);
        } else {
            break;
        }
        if (status <= 0) {
            failed_input = status < 0;
            break;
        }
        if (!skip)
            assigned++;
    }
    if (s->file && s->look >= 0)
        ungetc(s->look, s->file);
    return failed_input && !assigned ? EOF : assigned;
}

int vfscanf(FILE *f, const char *fmt, va_list ap) {
    if (fwide(f, -1) > 0)
        return EOF;
    Scan s = { .file = f };
    return scan(&s, fmt, ap);
}

int vscanf(const char *fmt, va_list ap) {
    return vfscanf(stdin, fmt, ap);
}

int vsscanf(const char *str, const char *fmt, va_list ap) {
    Scan s = { .text = (const unsigned char *)str };
    return scan(&s, fmt, ap);
}

int fscanf(FILE *f, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vfscanf(f, fmt, ap);
    va_end(ap);
    return n;
}

int scanf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vscanf(fmt, ap);
    va_end(ap);
    return n;
}

int sscanf(const char *str, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsscanf(str, fmt, ap);
    va_end(ap);
    return n;
}
