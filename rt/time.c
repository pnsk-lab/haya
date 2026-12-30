/* UTC, Gregorian calendar and the C locale. Local time is UTC so static
   executables do not need a timezone database or process initialization. */
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>

char *tzname[2] = {"UTC", "UTC"};
long timezone;
int daylight;
void tzset(void) {}

clock_t clock(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t) < 0)
        return -1;
    return t.tv_sec * CLOCKS_PER_SEC + t.tv_nsec / 1000;
}

int timespec_get(struct timespec *ts, int base) {
    if (base != TIME_UTC || clock_gettime(CLOCK_REALTIME, ts) < 0)
        return 0;
    return TIME_UTC;
}

time_t time(time_t *result) {
    struct timespec t;
    time_t value = timespec_get(&t, TIME_UTC) ? t.tv_sec : -1;
    if (result)
        *result = value;
    return value;
}

double difftime(time_t a, time_t b) {
    if (a < b)
        return -(double)((unsigned long)b - (unsigned long)a);
    return (double)((unsigned long)a - (unsigned long)b);
}

/* Calendar arithmetic requires floor division, including years before 1. */
static long floor_div(long x, long positive) {
    return x / positive - (x % positive < 0);
}

static int leap(long year) {
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

/* Days since 1970-01-01, which is day 719162 when 0001-01-01 is day zero. */
static long january(long year) {
    long n = year - 1;
    return 365 * n + floor_div(n, 4) - floor_div(n, 100) + floor_div(n, 400) - 719162;
}

static const int starts[2][13] = {
    {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365},
    {0, 31, 60, 91, 121, 152, 182, 213, 244, 274, 305, 335, 366}
};

struct tm *gmtime_r(const time_t *value, struct tm *out) {
    long days = floor_div(*value, 86400);
    long seconds = *value % 86400;
    if (seconds < 0)
        seconds += 86400;

    /* Estimate by the exact length of a 400-year cycle, then account for
       where leap days lie within this cycle. */
    long year = 1970 + floor_div(days * 400, 146097);
    while (january(year) > days)
        year--;
    while (january(year + 1) <= days)
        year++;
    if (year - 1900 < INT_MIN || year - 1900 > INT_MAX) {
        errno = EOVERFLOW;
        return NULL;
    }
    int yday = (int)(days - january(year));
    const int *months = starts[leap(year)];
    int month = 0;
    while (months[month + 1] <= yday)
        month++;
    out->tm_year = (int)(year - 1900);
    out->tm_yday = yday;
    out->tm_mon = month;
    out->tm_mday = yday - months[month] + 1;
    out->tm_wday = (int)(((days + 4) % 7 + 7) % 7);
    out->tm_hour = (int)(seconds / 3600);
    out->tm_min = (int)(seconds / 60 % 60);
    out->tm_sec = (int)(seconds % 60);
    out->tm_isdst = 0;
    out->tm_gmtoff = 0;
    out->tm_zone = "UTC";
    return out;
}

struct tm *gmtime(const time_t *value) {
    static struct tm result;
    return gmtime_r(value, &result);
}

struct tm *localtime_r(const time_t *value, struct tm *out) { return gmtime_r(value, out); }
struct tm *localtime(const time_t *value) { return gmtime(value); }

static time_t to_seconds(const struct tm *in) {
    long more_years = floor_div(in->tm_mon, 12);
    long year = 1900L + in->tm_year + more_years;
    long month = in->tm_mon - more_years * 12;
    long days = january(year) + starts[leap(year)][month] + in->tm_mday - 1;
    return days * 86400 + in->tm_hour * 3600L + in->tm_min * 60L + in->tm_sec;
}

time_t timegm(struct tm *in) {
    time_t seconds = to_seconds(in);
    return gmtime_r(&seconds, in) ? seconds : -1;
}

time_t timelocal(struct tm *in) { return timegm(in); }
time_t mktime(struct tm *in) { return timegm(in); }

static const char *const weekdays[] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"
};
static const char *const month_names[] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};

typedef struct {
    char *next;
    size_t left; /* includes trailing NUL; zero signals an overflow */
} Output;

static void put(Output *out, char c) {
    if (!out->left)
        return;
    if (--out->left)
        *out->next++ = c;
}

static void text(Output *out, const char *s, bool abbreviated) {
    for (int i = 0; s[i] && out->left && (!abbreviated || i < 3); i++)
        put(out, s[i]);
}

static void number(Output *out, long n, int width, char pad) {
    char reversed[24];
    int len = 0;
    unsigned long magnitude = n < 0 ? 0UL - (unsigned long)n : (unsigned long)n;
    do {
        reversed[len++] = (char)('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude);
    if (n < 0 && pad == '0')
        put(out, '-');
    if (n < 0)
        width--;
    while (len < width && out->left && pad) {
        put(out, pad);
        width--;
    }
    if (n < 0 && pad != '0')
        put(out, '-');
    while (len)
        put(out, reversed[--len]);
}

/* An ISO week belongs to the year containing its Thursday. */
static int iso_week(const struct tm *t, long *year) {
    int thursday = t->tm_yday + 3 - (t->tm_wday + 6) % 7;
    if (thursday < 0) {
        (*year)--;
        thursday += 365 + leap(*year);
    } else if (thursday >= 365 + leap(*year)) {
        thursday -= 365 + leap(*year);
        (*year)++;
    }
    return 1 + thursday / 7;
}

static void format_time(Output *out, const char *fmt, const struct tm *t) {
    while (*fmt && out->left) {
        if (*fmt != '%') {
            put(out, *fmt++);
            continue;
        }
        const char *begin = fmt++;
        char pad = '0';
        bool explicit_pad = true;
        if (*fmt == '-') {
            fmt++;
            pad = 0;
        } else if (*fmt == '_') {
            fmt++;
            pad = ' ';
        } else if (*fmt == '0') {
            fmt++;
        } else {
            explicit_pad = false;
        }
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9') {
            int digit = *fmt++ - '0';
            if (width > (INT_MAX - digit) / 10) {
                out->left = 0;
                return;
            }
            width = width * 10 + digit;
        }
        if (*fmt == 'E' || *fmt == 'O')
            fmt++;
        if (!*fmt) {
            text(out, begin, false);
            break;
        }
        char c = *fmt++;
        long year = t->tm_year + 1900L;
        long value;
        int digits = 2;
        const char *nested = NULL;
        switch (c) {
        case '%': put(out, '%'); continue;
        case 'n': put(out, '\n'); continue;
        case 't': put(out, '\t'); continue;
        case 'A': case 'a':
            text(out, (unsigned)t->tm_wday < 7 ? weekdays[t->tm_wday] : "?", c == 'a');
            continue;
        case 'B': case 'b': case 'h':
            text(out, (unsigned)t->tm_mon < 12 ? month_names[t->tm_mon] : "?", c != 'B');
            continue;
        case 'p': text(out, t->tm_hour < 12 ? "AM" : "PM", false); continue;
        case 'P': text(out, t->tm_hour < 12 ? "am" : "pm", false); continue;
        case 'Z': text(out, t->tm_zone ? t->tm_zone : "UTC", false); continue;
        case 'z': {
            long minutes = t->tm_gmtoff / 60;
            put(out, minutes < 0 ? '-' : '+');
            if (minutes < 0)
                minutes = -minutes;
            number(out, minutes / 60, 2, '0');
            number(out, minutes % 60, 2, '0');
            continue;
        }
        case 'c': nested = "%a %b %e %T %Y"; break;
        case 'x': case 'D': nested = "%m/%d/%y"; break;
        case 'X': case 'T': nested = "%H:%M:%S"; break;
        case 'r': nested = "%I:%M:%S %p"; break;
        case 'R': nested = "%H:%M"; break;
        case 'F': nested = "%Y-%m-%d"; break;
        case 'Y': value = year; digits = 1; break;
        case 'C': value = floor_div(year, 100); digits = 1; break;
        case 'y': value = (year % 100 + 100) % 100; break;
        case 'm': value = t->tm_mon + 1L; break;
        case 'd': case 'e': value = t->tm_mday; break;
        case 'I': case 'l': value = (t->tm_hour + 11L) % 12 + 1; break;
        case 'H': case 'k': value = t->tm_hour; break;
        case 'M': value = t->tm_min; break;
        case 'S': value = t->tm_sec; break;
        case 'j': value = t->tm_yday + 1L; digits = 3; break;
        case 'w': value = t->tm_wday; digits = 1; break;
        case 'u': value = t->tm_wday ? t->tm_wday : 7; digits = 1; break;
        case 'U': value = (t->tm_yday + 7L - t->tm_wday) / 7; break;
        case 'W': value = (t->tm_yday + 7L - (t->tm_wday + 6L) % 7) / 7; break;
        case 'V': value = iso_week(t, &year); break;
        case 'g': iso_week(t, &year); value = (year % 100 + 100) % 100; break;
        case 'G': iso_week(t, &year); value = year; digits = 1; break;
        case 's': value = to_seconds(t); digits = 1; break;
        default:
            while (begin != fmt)
                put(out, *begin++);
            continue;
        }
        if (nested) {
            format_time(out, nested, t);
        } else {
            if (!explicit_pad && (c == 'e' || c == 'k' || c == 'l'))
                pad = ' ';
            number(out, value, width ? width : digits, pad);
        }
    }
}

size_t strftime(char *dst, size_t n, const char *fmt, const struct tm *tm) {
    Output out = {dst, n};
    format_time(&out, fmt, tm);
    if (!out.left)
        return 0;
    *out.next = 0;
    return n - out.left;
}

size_t strftime_l(char *dst, size_t n, const char *fmt, const struct tm *tm, locale_t loc) {
    (void)loc;
    return strftime(dst, n, fmt, tm);
}

char *asctime_r(const struct tm *tm, char *s) {
    if (strftime(s, 26, "%a %b %e %T %Y\n", tm))
        return s;
    errno = EOVERFLOW;
    return NULL;
}

char *asctime(const struct tm *tm) {
    static char s[26];
    return asctime_r(tm, s);
}

char *ctime_r(const time_t *t, char *s) {
    struct tm tm;
    return localtime_r(t, &tm) ? asctime_r(&tm, s) : NULL;
}

char *ctime(const time_t *t) {
    struct tm *tm = localtime(t);
    return tm ? asctime(tm) : NULL;
}
