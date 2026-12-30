#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <limits.h>
#include <string.h>
#include <time.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

int main(void) {
    struct tm tm;
    time_t t = -1;
    CHECK(gmtime_r(&t, &tm) == &tm);
    CHECK(tm.tm_year == 69 && tm.tm_mon == 11 && tm.tm_mday == 31);
    CHECK(tm.tm_wday == 3 && tm.tm_yday == 364);
    CHECK(!strcmp(asctime(&tm), "Wed Dec 31 23:59:59 1969\n"));

    /* December 31 belongs to ISO week 1 of the following year. */
    char s[64];
    const char *fmt = "%F %T %G-W%V-%u %j %z";
    size_t n = strftime(s, sizeof(s), fmt, &tm);
    CHECK(n && !strcmp(s, "1969-12-31 23:59:59 1970-W01-3 365 +0000"));
    s[n] = '!';
    CHECK(strftime(s, n, fmt, &tm) == 0 && s[n] == '!');
    CHECK(strftime(s, n + 1, fmt, &tm) == n && !s[n]);
    CHECK(timegm(&tm) == -1);

    struct tm leap = {.tm_year = 100, .tm_mon = 2, .tm_mday = 0};
    CHECK(timegm(&leap) == 951782400);
    CHECK(leap.tm_yday == 59 && leap.tm_mon == 1 && leap.tm_mday == 29);
    struct tm century = {.tm_year = 200, .tm_mon = 1, .tm_mday = 29};
    CHECK(timegm(&century) == 4107542400L);
    CHECK(century.tm_mon == 2 && century.tm_mday == 1);

    t = LONG_MAX;
    errno = 0;
    CHECK(!gmtime_r(&t, &tm) && errno == EOVERFLOW);
    CHECK(difftime(LONG_MAX, LONG_MIN) == 0x1p64);

    struct timespec now;
    CHECK(timespec_get(&now, TIME_UTC) == TIME_UTC);
    CHECK(now.tv_nsec >= 0 && now.tv_nsec < 1000000000L);
    CHECK(clock() != (clock_t)-1);
    return 0;
}
