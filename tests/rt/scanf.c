#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

static int scan_text(const char *s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsscanf(s, fmt, ap);
    va_end(ap);
    return n;
}

static int scan_file(FILE *f, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vfscanf(f, fmt, ap);
    va_end(ap);
    return n;
}

int main(void) {
    int a, b, n = -1;
    unsigned u, v;
    char word[32], c;
    CHECK(sscanf("  -0x42/0077/17/FF!", "%i/%i/%o/%x%n%c",
                 &a, &b, &u, &v, &n, &c) == 5);
    CHECK(a == -66 && b == 63 && u == 15 && v == 255 && n == 18 && c == '!');
    CHECK(sscanf("12% 345", "%d%% %2d%d", &a, &b, &n) == 3);
    CHECK(a == 12 && b == 34 && n == 5);
    CHECK(sscanf("   ", "%d", &a) == EOF && sscanf("abc", "%d", &a) == 0);
    CHECK(sscanf("7", "%d %d", &a, &b) == 1 && a == 7);

    signed char sc;
    unsigned short us;
    long l;
    long long ll;
    size_t z;
    intmax_t j;
    ptrdiff_t t;
    CHECK(scan_text("-12 65535 19 -9223372036854775808 18446744073709551615 31 -8",
                    "%hhd %hu %ld %lld %zu %jd %td", &sc, &us, &l, &ll,
                    &z, &j, &t) == 7);
    CHECK(sc == -12 && us == 65535 && l == 19 && ll == LLONG_MIN &&
          z == SIZE_MAX && j == 31 && t == -8);
    void *p = NULL;
    CHECK(snprintf(word, sizeof word, "%p", (void *)&a) > 0);
    CHECK(sscanf(word, "%p", &p) == 1 && p == &a);

    char tail[16], raw[4] = "xxx";
    CHECK(sscanf("key=value 42!", "%31[a-z]=%15[^ ] %*d%c",
                 word, tail, &c) == 3);
    CHECK(!strcmp(word, "key") && !strcmp(tail, "value") && c == '!');
    CHECK(sscanf("]-]XYZ", "%3[]-]%2c%c", word, raw, &c) == 3);
    CHECK(!strcmp(word, "]-]") && !strcmp(raw, "XYx") && c == 'Z');
    CHECK(sscanf(" skip testing", "%*s %4s%n", word, &n) == 1);
    CHECK(!strcmp(word, "test") && n == 10);
    wchar_t wide[5];
    CHECK(sscanf(" xy!", "%2ls%lc", wide, &wide[3]) == 2);
    CHECK(wide[0] == 'x' && wide[1] == 'y' && !wide[2] && wide[3] == '!');

    float x;
    double y;
    long double w;
    CHECK(sscanf("-.5 0x1.8p+3 125e-2/", "%f %la %Lf%c", &x, &y, &w, &c) == 4);
    CHECK(x == -0.5f && y == 12.0 && w == 1.25L && c == '/');
    char mantissa[520];
    memset(mantissa, '0', sizeof mantissa);
    mantissa[0] = '2';
    mantissa[1] = '.';
    mantissa[2] = '5';
    mantissa[519] = 0;
    CHECK(sscanf(mantissa, "%lf%n", &y, &n) == 1 && y == 2.5 && n == 519);

    FILE *f = tmpfile();
    CHECK(f && !setvbuf(f, NULL, _IOFBF, 7));
    CHECK(fputs("23,alpha\n45;end", f) >= 0);
    CHECK(ftell(f) == 15 && !fseek(f, 0, SEEK_SET));
    CHECK(fscanf(f, "%d", &a) == 1 && a == 23 && ftell(f) == 2);
    CHECK(fscanf(f, "%d", &b) == 0 && getc(f) == ',');
    CHECK(scan_file(f, "%31s%d", word, &b) == 2 && !strcmp(word, "alpha") && b == 45);
    CHECK(fgetc(f) == ';' && fgets(tail, sizeof tail, f) && !strcmp(tail, "end"));
    CHECK(fscanf(f, "%c", &c) == EOF && feof(f) && !ferror(f));
    CHECK(ungetc('7', f) == '7' && !feof(f));
    CHECK(fscanf(f, "%d", &a) == 1 && a == 7);
    CHECK(!fclose(f));
    return 0;
}
