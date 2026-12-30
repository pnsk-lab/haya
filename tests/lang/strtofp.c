#include <errno.h>
#include <stdlib.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

int main(void)
{
    char *end;
    const char *s = "  -.5e+2m";
    CHECK(strtod(s, &end) == -50 && *end == 'm');
    s = "  --3";
    CHECK(strtod(s, &end) == 0 && end == s);
    CHECK(strtod("1e-z", &end) == 1 && *end == 'e');
    CHECK(strtof("0x1.Ap+2!", &end) == 6.5f && *end == '!');
    CHECK(strtod("0x.8", &end) == 0.5 && !*end);
    CHECK(strtod("0x", &end) == 0 && *end == 'x');
    CHECK(strtof("1.0000000596046447753906250000001", 0) == 0x1.000002p0f);
    CHECK(strtold("0x1.0000000000000002p0", 0) == 0x1.0000000000000002p0L);
    CHECK(atof(" -2.5tail") == -2.5);
    CHECK(strtod("-inFInity?", &end) < -1.7e308 && *end == '?');
    double nan = strtod("NaN(tag)!!", &end);
    CHECK(nan != nan && *end == '!');
    errno = 0;
    CHECK(strtod("1e+9999999", 0) > 1.7e308 && errno == ERANGE);
    errno = 0;
    CHECK(strtof("1e-9999999", 0) == 0 && errno == ERANGE);
    return 0;
}
