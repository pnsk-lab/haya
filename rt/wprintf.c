/* Wide formatted output for the standalone UTF-8 runtime. Width, precision
   and the count stored by %n are in wide characters, including for %s. */
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Shared parser and numeric rendering in printf.c. Returns -1 on failure,
   zero on completion, or the character/string conversion left to perform. */
int __haya_wfield(const char *spec, va_list *ap, size_t count,
                   bool (*send)(void *, const char *, size_t), void *ctx,
                   int *width, int *precision);

typedef struct {
    FILE *stream;
    wchar_t *buf;
    size_t capacity, count;
} WideOutput;

static bool invalid(void) {
    errno = EILSEQ;
    return false;
}

static bool put(WideOutput *out, wchar_t c) {
    if (out->count == INT_MAX) {
        errno = EOVERFLOW;
        return false;
    }
    if (out->stream) {
        if (fputwc(c, out->stream) == WEOF)
            return false;
    } else {
        if (out->count == out->capacity)
            return false;
        out->buf[out->count] = c;
    }
    out->count++;
    return true;
}

static bool ascii(void *ctx, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (!put(ctx, s[i]))
            return false;
    return true;
}

static bool spaces(WideOutput *out, long n) {
    while (n-- > 0)
        if (!put(out, L' '))
            return false;
    return true;
}

static bool wide(WideOutput *out, const wchar_t *s, size_t len, int width) {
    if (!spaces(out, width - (long)len))
        return false;
    for (size_t i = 0; i < len; i++)
        if (!put(out, s[i]))
            return false;
    return spaces(out, -width - (long)len);
}

/* Only right-justification needs a sizing pass. Stop immediately at the
   precision limit so an unconverted suffix need not be valid UTF-8. */
static long convert(WideOutput *out, const char *s, long limit) {
    mbstate_t state = {0};
    long n = 0;
    while (n < limit && *s) {
        wchar_t c;
        size_t bytes = mbrtowc(&c, s, 4, &state);
        if (bytes == (size_t)-1 || bytes == (size_t)-2) {
            errno = EILSEQ;
            return -1;
        }
        if (out && !put(out, c))
            return -1;
        s += bytes;
        n++;
    }
    return n;
}

static bool text(WideOutput *out, int conv, int width, int precision,
                 va_list *ap, int saved_errno) {
    if (conv == 'c' || conv == 'C') {
        wint_t c = conv == 'C' ? va_arg(*ap, wint_t)
                               : btowc((unsigned char)va_arg(*ap, int));
        if (c == WEOF)
            return invalid();
        wchar_t wc = (wchar_t)c;
        return wide(out, &wc, 1, width);
    }

    long limit = precision < 0 ? LONG_MAX : precision;
    const char *s = NULL;
    if (conv == 'S') {
        const wchar_t *w = va_arg(*ap, const wchar_t *);
        if (w)
            return wide(out, w, wcsnlen(w, (size_t)limit), width);
    } else {
        s = conv == 'm' ? strerror(saved_errno) : va_arg(*ap, const char *);
    }
    if (!s)
        return wide(out, L"(null)", limit < 6 ? 0 : 6, width);
    if (width > 0) {
        long n = convert(NULL, s, limit);
        if (n < 0 || !spaces(out, width - n))
            return false;
    }
    long n = convert(out, s, limit);
    return n >= 0 && spaces(out, -width - n);
}

/* Conversion directives contain ASCII, even when the surrounding format
   contains arbitrary Unicode. Copy one directive without the leading %. */
static bool field(WideOutput *out, const wchar_t **format, va_list *ap,
                  int saved_errno) {
    const wchar_t *p = *format;
    const wchar_t *end = p;
    while (*end && (unsigned)*end < 128 &&
           strchr("-+ 0#'*.123456789hljztLqZ", *end))
        end++;
    if (!*end || (unsigned)*end >= 128) {
        errno = EINVAL;
        return false;
    }
    size_t n = (size_t)(end + 1 - p);
    char local[48];
    char *spec = n < sizeof(local) ? local : malloc(n + 1);
    if (!spec)
        return false;
    for (size_t i = 0; i < n; i++)
        spec[i] = (char)p[i];
    spec[n] = 0;
    *format = end + 1;
    int width, precision;
    int conv = __haya_wfield(spec, ap, out->count, ascii, out, &width, &precision);
    if (spec != local)
        free(spec);
    if (conv <= 0)
        return conv == 0;
    return text(out, conv, width, precision, ap, saved_errno);
}

static int format_wide(WideOutput *out, const wchar_t *p, va_list args) {
    int saved_errno = errno;
    va_list ap;
    va_copy(ap, args);
    bool ok = true;
    while (ok && *p) {
        wchar_t c = *p++;
        if (c != L'%')
            ok = put(out, c);
        else if (*p == L'%')
            ok = put(out, *p++);
        else
            ok = field(out, &p, &ap, saved_errno);
    }
    va_end(ap);
    return ok ? (int)out->count : -1;
}

int vswprintf(wchar_t *s, size_t n, const wchar_t *fmt, va_list ap) {
    if (!n)
        return -1;
    WideOutput out = {.buf = s, .capacity = n - 1};
    int result = format_wide(&out, fmt, ap);
    s[out.count] = 0;
    return result;
}

int swprintf(wchar_t *s, size_t n, const wchar_t *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int result = vswprintf(s, n, fmt, ap);
    va_end(ap);
    return result;
}

int vfwprintf(FILE *stream, const wchar_t *fmt, va_list ap) {
    if (fwide(stream, 1) < 0)
        return -1;
    WideOutput out = {.stream = stream};
    return format_wide(&out, fmt, ap);
}

int fwprintf(FILE *stream, const wchar_t *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int result = vfwprintf(stream, fmt, ap);
    va_end(ap);
    return result;
}

int vwprintf(const wchar_t *fmt, va_list ap) {
    return vfwprintf(stdout, fmt, ap);
}

int wprintf(const wchar_t *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int result = vfwprintf(stdout, fmt, ap);
    va_end(ap);
    return result;
}
