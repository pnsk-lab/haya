/* The standalone runtime implements the C locale.  Keep EOF distinct from
   all bytes, including 0xff.  Unsigned range checks also reject EOF. */
#include <ctype.h>
#include <limits.h>
#include <locale.h>
#include <string.h>
#include <wctype.h>

int isupper(int c) { return (unsigned)c - 'A' < 26; }
int islower(int c) { return (unsigned)c - 'a' < 26; }
int isalpha(int c) { return ((unsigned)c | 32) - 'a' < 26; }
int isdigit(int c) { return (unsigned)c - '0' < 10; }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isxdigit(int c) { return isdigit(c) || ((unsigned)c | 32) - 'a' < 6; }
int isprint(int c) { return (unsigned)c - 32 < 95; }
int isgraph(int c) { return (unsigned)c - 33 < 94; }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int iscntrl(int c) { return (unsigned)c < 32 || c == 127; }
int isblank(int c) { return c == ' ' || c == '\t'; }
int isspace(int c) { return c == ' ' || (unsigned)c - '\t' < 5; }
int isascii(int c) { return (unsigned)c < 128; }
int toascii(int c) { return c & 127; }

int tolower(int c) {
    if (c >= -128 && c < -1)
        return (unsigned char)c;
    return isupper(c) ? c + 32 : c;
}

int toupper(int c) {
    if (c >= -128 && c < -1)
        return (unsigned char)c;
    return islower(c) ? c - 32 : c;
}

#define WITH_LOCALE(fn) int fn##_l(int c, locale_t loc) { (void)loc; return fn(c); }
WITH_LOCALE(isupper)
WITH_LOCALE(islower)
WITH_LOCALE(isalpha)
WITH_LOCALE(isdigit)
WITH_LOCALE(isalnum)
WITH_LOCALE(isxdigit)
WITH_LOCALE(isprint)
WITH_LOCALE(isgraph)
WITH_LOCALE(ispunct)
WITH_LOCALE(iscntrl)
WITH_LOCALE(isblank)
WITH_LOCALE(isspace)
WITH_LOCALE(tolower)
WITH_LOCALE(toupper)

/* The single locale uses ASCII classes, bytewise collation and UTF-8
   conversions. Locale aliases all select the same immutable tables. */
char *setlocale(int category, const char *name) {
    if (category < LC_CTYPE || category > LC_IDENTIFICATION)
        return NULL;
    if (!name || !*name || !strcmp(name, "C") || !strcmp(name, "POSIX") ||
        !strcmp(name, "C.UTF-8") || !strcmp(name, "C.utf8"))
        return "C";
    return NULL;
}

struct lconv *localeconv(void) {
    static struct lconv c = {
        ".", "", "", "", "", "", "", "", "", "",
        CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX,
        CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX
    };
    return &c;
}

#define WIDE_CLASS(name)                                               \
    int isw##name(wint_t c) { return c < 128 && is##name((int)c); }    \
    int isw##name##_l(wint_t c, locale_t loc) {                        \
        (void)loc;                                                     \
        return isw##name(c);                                           \
    }
WIDE_CLASS(alnum)
WIDE_CLASS(alpha)
WIDE_CLASS(blank)
WIDE_CLASS(cntrl)
WIDE_CLASS(digit)
WIDE_CLASS(graph)
WIDE_CLASS(lower)
WIDE_CLASS(print)
WIDE_CLASS(punct)
WIDE_CLASS(space)
WIDE_CLASS(upper)
WIDE_CLASS(xdigit)

#define CLASS(name) { #name, isw##name }
static const struct {
    const char *name;
    int (*test)(wint_t);
} classes[] = {
    CLASS(alnum), CLASS(alpha), CLASS(blank), CLASS(cntrl), CLASS(digit), CLASS(graph),
    CLASS(lower), CLASS(print), CLASS(punct), CLASS(space), CLASS(upper), CLASS(xdigit)
};

wctype_t wctype(const char *name) {
    for (size_t i = 0; i < sizeof classes / sizeof *classes; i++)
        if (!strcmp(name, classes[i].name))
            return i + 1;
    return 0;
}

int iswctype(wint_t c, wctype_t kind) {
    return kind && kind <= sizeof classes / sizeof *classes && classes[kind - 1].test(c);
}

wint_t towlower(wint_t c) { return iswupper(c) ? c + 32 : c; }
wint_t towupper(wint_t c) { return iswlower(c) ? c - 32 : c; }

static const int lower = 1, upper = 2;

wctrans_t wctrans(const char *name) {
    if (!strcmp(name, "tolower")) return &lower;
    if (!strcmp(name, "toupper")) return &upper;
    return NULL;
}

wint_t towctrans(wint_t c, wctrans_t transform) {
    if (transform == &lower) return towlower(c);
    if (transform == &upper) return towupper(c);
    return c;
}

wctype_t wctype_l(const char *s, locale_t loc) { (void)loc; return wctype(s); }
wctrans_t wctrans_l(const char *s, locale_t loc) { (void)loc; return wctrans(s); }
wint_t towlower_l(wint_t c, locale_t loc) { (void)loc; return towlower(c); }
wint_t towupper_l(wint_t c, locale_t loc) { (void)loc; return towupper(c); }
int iswctype_l(wint_t c, wctype_t k, locale_t loc) { (void)loc; return iswctype(c, k); }
wint_t towctrans_l(wint_t c, wctrans_t t, locale_t loc) { (void)loc; return towctrans(c, t); }
