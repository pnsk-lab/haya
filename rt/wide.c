/* Restartable UTF-8 and UTF-16 conversion for the standalone runtime.
   Positive __count is the remaining UTF-8 byte count. The value -1
   denotes one UTF-16 code unit queued by mbrtoc16 or c16rtomb. */
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <uchar.h>
#include <wchar.h>
#include <wctype.h>

size_t __ctype_get_mb_cur_max(void) { return 4; }
int mbsinit(const mbstate_t *ps) { return !ps || !ps->__count; }
wint_t btowc(int c) { return (unsigned)c < 128 ? (wint_t)c : WEOF; }
int wctob(wint_t c) { return c < 128 ? (int)c : -1; }

static size_t invalid(mbstate_t *ps) {
    if (ps)
        ps->__count = 0;
    errno = EILSEQ;
    return (size_t)-1;
}

static size_t decode(unsigned *out, const char *s, size_t n, mbstate_t *ps) {
    if (!s) {
        s = "";
        n = 1;
        out = NULL;
    }
    if (!n)
        return (size_t)-2;
    unsigned need = ps->__count;
    unsigned u;
    size_t used = 0;
    if (need) {
        if (need > 3)
            return invalid(ps);
        u = ps->__data;
    } else {
        unsigned b = (unsigned char)s[used++];
        if (b < 128) {
            if (out)
                *out = b;
            return b != 0;
        }
        if (b < 0xc2 || b > 0xf4)
            return invalid(ps);
        need = b < 0xe0 ? 1 : b < 0xf0 ? 2 : 3;
        u = b & (63u >> need);
    }
    while (need) {
        if (used == n) {
            ps->__count = (int)need;
            ps->__data = u;
            return (size_t)-2;
        }
        unsigned b = (unsigned char)s[used++];
        if ((b & 0xc0) != 0x80)
            return invalid(ps);
        /* Reject an impossible prefix immediately, including overlong
           encodings, surrogates and scalars beyond U+10FFFF. */
        if (need == 3 && ((u == 0 && b < 0x90) || (u == 4 && b >= 0x90)))
            return invalid(ps);
        if (need == 2 && ((u == 0 && b < 0xa0) || (u == 13 && b >= 0xa0)))
            return invalid(ps);
        u = (u << 6) | (b & 63);
        need--;
    }
    ps->__count = 0;
    if (out)
        *out = u;
    return used;
}

size_t mbrtowc(wchar_t *out, const char *s, size_t n, mbstate_t *ps) {
    static mbstate_t implicit;
    unsigned u;
    size_t result = decode(&u, s, n, ps ? ps : &implicit);
    if (out && s && result <= 4)
        *out = (wchar_t)u;
    return result;
}

size_t mbrlen(const char *s, size_t n, mbstate_t *ps) {
    static mbstate_t implicit;
    return decode(NULL, s, n, ps ? ps : &implicit);
}

int mbtowc(wchar_t *out, const char *s, size_t n) {
    mbstate_t state = {0};
    size_t result = mbrtowc(out, s, n, &state);
    return result <= 4 ? (int)result : -1;
}

int mblen(const char *s, size_t n) { return mbtowc(NULL, s, n); }

size_t mbrtoc32(char32_t *out, const char *s, size_t n, mbstate_t *ps) {
    static mbstate_t implicit;
    return decode(out, s, n, ps ? ps : &implicit);
}

size_t mbrtoc16(char16_t *out, const char *s, size_t n, mbstate_t *ps) {
    static mbstate_t implicit;
    if (!ps)
        ps = &implicit;
    if (ps->__count == -1) {
        if (out && s)
            *out = (char16_t)ps->__data;
        ps->__count = 0;
        return (size_t)-3;
    }
    unsigned u;
    size_t result = decode(&u, s, n, ps);
    if (!s || result > 4)
        return result;
    if (u >= 0x10000) {
        u -= 0x10000;
        ps->__count = -1;
        ps->__data = 0xdc00 + (u & 1023);
        u = 0xd800 + (u >> 10);
    }
    if (out)
        *out = (char16_t)u;
    return result;
}

static size_t encode(char *out, unsigned u) {
    if (!out)
        return 1;
    if (u < 128) {
        *out = (char)u;
        return 1;
    }
    if (u > 0x10ffff || u - 0xd800 < 0x800)
        return invalid(NULL);
    size_t n = u < 0x800 ? 2 : u < 0x10000 ? 3 : 4;
    for (size_t i = n - 1; i; i--) {
        out[i] = (char)(0x80 | (u & 63));
        u >>= 6;
    }
    out[0] = (char)((n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0) | u);
    return n;
}

size_t wcrtomb(char *out, wchar_t c, mbstate_t *ps) {
    if (ps)
        ps->__count = 0;
    return encode(out, (unsigned)c);
}

int wctomb(char *out, wchar_t c) {
    return out ? (int)encode(out, (unsigned)c) : 0;
}

size_t c32rtomb(char *out, char32_t c, mbstate_t *ps) {
    if (ps)
        ps->__count = 0;
    return encode(out, c);
}

size_t c16rtomb(char *out, char16_t c, mbstate_t *ps) {
    static mbstate_t implicit;
    if (!ps)
        ps = &implicit;
    if (!out)
        c = 0;
    if (ps->__count == -1) {
        ps->__count = 0;
        if ((c & 0xfc00) != 0xdc00)
            return invalid(ps);
        return encode(out, ps->__data + (c & 1023));
    }
    if ((c & 0xfc00) == 0xd800) {
        ps->__count = -1;
        ps->__data = 0x10000 + ((c & 1023) << 10);
        return 0;
    }
    return encode(out, c);
}

/* Sizing calls must leave both the source cursor and conversion state
   untouched. Bounded calls can consume a prefix of a UTF-8 sequence. */
size_t mbsnrtowcs(wchar_t *out, const char **source, size_t n, size_t cap, mbstate_t *ps) {
    static mbstate_t implicit;
    mbstate_t scratch;
    if (!ps)
        ps = &implicit;
    if (!out) {
        scratch = *ps;
        ps = &scratch;
        cap = SIZE_MAX;
    }
    const char *s = *source;
    size_t count = 0;
    while (n && count < cap) {
        unsigned u;
        size_t k = decode(&u, s, n, ps);
        if (k == (size_t)-2) {
            s += n;
            break;
        }
        if (k == (size_t)-1) {
            count = k;
            break;
        }
        if (out)
            out[count] = (wchar_t)u;
        if (!k) {
            s = NULL;
            break;
        }
        n -= k;
        s += k;
        count++;
    }
    if (out)
        *source = s;
    return count;
}

size_t mbsrtowcs(wchar_t *out, const char **source, size_t cap, mbstate_t *ps) {
    static mbstate_t implicit;
    return mbsnrtowcs(out, source, SIZE_MAX, cap, ps ? ps : &implicit);
}

size_t mbstowcs(wchar_t *out, const char *s, size_t cap) {
    mbstate_t state = {0};
    return mbsrtowcs(out, &s, cap, &state);
}

size_t wcsnrtombs(char *out, const wchar_t **source, size_t n, size_t cap, mbstate_t *ps) {
    (void)ps; /* UTF-8 has no shift state between complete scalars. */
    const wchar_t *s = *source;
    size_t count = 0;
    if (!out)
        cap = SIZE_MAX;
    while (n && count < cap) {
        char bytes[4];
        size_t k = encode(bytes, (unsigned)*s);
        if (k == (size_t)-1) {
            count = k;
            break;
        }
        if (k > cap - count)
            break;
        if (out)
            memcpy(out + count, bytes, k);
        if (!*s) {
            s = NULL;
            break;
        }
        count += k;
        n--;
        s++;
    }
    if (out)
        *source = s;
    return count;
}

size_t wcsrtombs(char *out, const wchar_t **source, size_t cap, mbstate_t *ps) {
    return wcsnrtombs(out, source, SIZE_MAX, cap, ps);
}

size_t wcstombs(char *out, const wchar_t *src, size_t cap) {
    return wcsrtombs(out, &src, cap, NULL);
}

size_t wcsnlen(const wchar_t *s, size_t n) {
    size_t i = 0;
    while (i < n && s[i])
        i++;
    return i;
}
size_t wcslen(const wchar_t *s) { return wcsnlen(s, SIZE_MAX); }

wchar_t *wmemcpy(wchar_t *d, const wchar_t *s, size_t n) {
    return memcpy(d, s, n * sizeof(*d));
}

wchar_t *wmemmove(wchar_t *d, const wchar_t *s, size_t n) {
    return memmove(d, s, n * sizeof(*d));
}

wchar_t *wmemset(wchar_t *d, wchar_t c, size_t n) {
    for (size_t i = 0; i < n; i++)
        d[i] = c;
    return d;
}

wchar_t *wmemchr(const wchar_t *s, wchar_t c, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (s[i] == c)
            return (wchar_t *)(s + i);
    return NULL;
}

int wmemcmp(const wchar_t *a, const wchar_t *b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    return 0;
}

wchar_t *wcpcpy(wchar_t *d, const wchar_t *s) {
    while ((*d = *s++))
        d++;
    return d;
}

wchar_t *wcpncpy(wchar_t *d, const wchar_t *s, size_t n) {
    size_t k = wcsnlen(s, n);
    wmemcpy(d, s, k);
    return wmemset(d + k, 0, n - k);
}

wchar_t *wcscpy(wchar_t *d, const wchar_t *s) {
    wcpcpy(d, s);
    return d;
}

wchar_t *wcsncpy(wchar_t *d, const wchar_t *s, size_t n) {
    wcpncpy(d, s, n);
    return d;
}

wchar_t *wcscat(wchar_t *d, const wchar_t *s) {
    wcpcpy(d + wcslen(d), s);
    return d;
}

wchar_t *wcsncat(wchar_t *d, const wchar_t *s, size_t n) {
    size_t end = wcslen(d), len = wcsnlen(s, n);
    wmemcpy(d + end, s, len);
    d[end + len] = 0;
    return d;
}

wchar_t *wcsdup(const wchar_t *s) {
    size_t n = wcslen(s) + 1;
    wchar_t *d = malloc(sizeof(*d) * n);
    return d ? wmemcpy(d, s, n) : NULL;
}

int wcsncmp(const wchar_t *a, const wchar_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
        if (!a[i])
            break;
    }
    return 0;
}

int wcscmp(const wchar_t *a, const wchar_t *b) { return wcsncmp(a, b, SIZE_MAX); }
int wcscoll(const wchar_t *a, const wchar_t *b) { return wcscmp(a, b); }

int wcsncasecmp(const wchar_t *a, const wchar_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        wint_t x = towlower(a[i]), y = towlower(b[i]);
        if (x != y)
            return x < y ? -1 : 1;
        if (!x)
            break;
    }
    return 0;
}
int wcscasecmp(const wchar_t *a, const wchar_t *b) { return wcsncasecmp(a, b, SIZE_MAX); }

size_t wcsxfrm(wchar_t *d, const wchar_t *s, size_t n) {
    size_t k = wcslen(s);
    if (n)
        wmemcpy(d, s, k < n ? k + 1 : n);
    return k;
}

wchar_t *wcschr(const wchar_t *s, wchar_t c) {
    while (*s != c) {
        if (!*s)
            return NULL;
        s++;
    }
    return (wchar_t *)s;
}

wchar_t *wcsrchr(const wchar_t *s, wchar_t c) {
    const wchar_t *last = NULL;
    do {
        if (*s == c)
            last = s;
    } while (*s++);
    return (wchar_t *)last;
}

size_t wcsspn(const wchar_t *s, const wchar_t *set) {
    size_t n = 0;
    while (s[n] && wcschr(set, s[n]))
        n++;
    return n;
}

size_t wcscspn(const wchar_t *s, const wchar_t *set) {
    size_t n = 0;
    while (s[n] && !wcschr(set, s[n]))
        n++;
    return n;
}

wchar_t *wcspbrk(const wchar_t *s, const wchar_t *set) {
    s += wcscspn(s, set);
    return *s ? (wchar_t *)s : NULL;
}

wchar_t *wcsstr(const wchar_t *s, const wchar_t *needle) {
    if (!*needle)
        return (wchar_t *)s;
    size_t n = wcslen(needle);
    while ((s = wcschr(s, *needle))) {
        if (!wcsncmp(s + 1, needle + 1, n - 1))
            return (wchar_t *)s;
        s++;
    }
    return NULL;
}

wchar_t *wcstok(wchar_t *s, const wchar_t *set, wchar_t **next) {
    if (!s)
        s = *next;
    if (!s)
        return NULL;
    s += wcsspn(s, set);
    wchar_t *end = s + wcscspn(s, set);
    if (*end)
        *end++ = 0;
    *next = end;
    return *s ? s : NULL;
}

/* All characters in the C locale's numeric syntax are ASCII, so byte and
   wide offsets agree up to the first non-ASCII character. */
static char *number_text(const wchar_t *s, char *buf, size_t cap) {
    size_t n = 0;
    while (s[n] && (unsigned)s[n] < 128)
        n++;
    if (n >= cap) {
        buf = malloc(n + 1);
        if (!buf)
            return NULL;
    }
    for (size_t i = 0; i < n; i++)
        buf[i] = (char)s[i];
    buf[n] = 0;
    return buf;
}

#define PARSE_NUMBER(type, signature, conversion)             \
    type signature {                                         \
        char local[128];                                     \
        char *p = number_text(s, local, sizeof local);        \
        if (!p) {                                            \
            if (end) *end = (wchar_t *)s;                    \
            return 0;                                        \
        }                                                    \
        char *tail = p;                                      \
        type result = conversion;                            \
        if (end) *end = (wchar_t *)s + (tail - p);           \
        if (p != local) free(p);                             \
        return result;                                       \
    }
#define INTEGER(type, name) \
    PARSE_NUMBER(type, wcs##name(const wchar_t *s, wchar_t **end, int base), \
                 str##name(p, &tail, base))
#define REAL(type, name) \
    PARSE_NUMBER(type, wcs##name(const wchar_t *s, wchar_t **end), str##name(p, &tail))
INTEGER(long, tol)
INTEGER(long long, toll)
INTEGER(unsigned long, toul)
INTEGER(unsigned long long, toull)
REAL(double, tod)
REAL(float, tof)
REAL(long double, told)

intmax_t wcstoimax(const wchar_t *s, wchar_t **end, int base) {
    return wcstol(s, end, base);
}

uintmax_t wcstoumax(const wchar_t *s, wchar_t **end, int base) {
    return wcstoul(s, end, base);
}

/* UTF-8 leaves the ASCII format directives unchanged. The wide and byte
   bounds are independent, so also check the resulting character count. */
size_t wcsftime(wchar_t *out, size_t n, const wchar_t *fmt, const struct tm *tm) {
    if (!n || n > SIZE_MAX / 4)
        return 0;
    size_t len = wcstombs(NULL, fmt, 0);
    if (len >= SIZE_MAX - n * 4)
        return 0;
    size_t size = len + 1 + n * 4;
    char local[512];
    char *format = size <= sizeof local ? local : malloc(size);
    if (!format)
        return 0;
    wcstombs(format, fmt, len + 1);
    char *buf = format + len + 1;
    size_t count = 0;
    if (strftime(buf, n * 4, format, tm))
        count = mbstowcs(out, buf, n);
    else
        *out = 0;
    if (format != local)
        free(format);
    return count < n ? count : 0;
}
