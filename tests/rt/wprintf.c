#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>

#define CHECK(test) do { if (!(test)) return __LINE__; } while (0)

static int matches(const wchar_t *expected, const wchar_t *fmt, ...) {
    wchar_t buf[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vswprintf(buf, 128, fmt, ap);
    va_end(ap);
    return n == (int)wcslen(expected) && !wcscmp(buf, expected);
}

static int write_to(FILE *stream, const wchar_t *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = stream ? vfwprintf(stream, fmt, ap) : vwprintf(fmt, ap);
    va_end(ap);
    return n;
}

int main(void) {
    CHECK(setlocale(LC_CTYPE, "C.UTF-8"));
    CHECK(matches(L"速度 🙂 100%", L"速度 %lc %d%%", (wint_t)L'🙂', 100));
    CHECK(matches(L"[    あé][日本  ][!  ][  速]", L"[%*.*s][%-4.2ls][%-3c][%3lc]",
                  6, 2, "あé🙂", L"日本語", '!', (wint_t)L'速'));
    CHECK(matches(L"速   :あé", L"%*.*s:%.*ls", -4, 1, "速さ", -1, L"あé"));
    CHECK(matches(L"-128:65535:-8:18446744073709551615:0xff", L"%hhd:%hu:%td:%zu:%#x",
                  -128, 65535, (ptrdiff_t)-8, SIZE_MAX, 255u));
    CHECK(matches(L"-9223372036854775808 0x440 007", L"%lld %p %03jd",
                  LLONG_MIN, (void *)(uintptr_t)0x440, (intmax_t)7));
    CHECK(matches(L"+0001.25 3.500e+00 1.50 0x8p-3", L"%+08.2f %.3e %#.3g %La",
                  1.25, 3.5, 1.5, 1.L));
    CHECK(matches(L"1 2 3 4 5 6 7 8 9 10!", L"%g %g %g %g %g %g %g %g %g %Lg%s",
                  1., 2., 3., 4., 5., 6., 7., 8., 9., 10.L, "!"));

    wchar_t buf[640];
    int n = 0;
    signed char small;
    long long large;
    CHECK(swprintf(buf, 640, L"字%hhn%s%n%04u%lln", &small, "é🙂", &n, 1u, &large) == 7);
    CHECK(small == 1 && n == 3 && large == 7 && !wcscmp(buf, L"字é🙂0001"));
    CHECK(swprintf(buf, 640, L"%0600u", 9u) == 600 && buf[599] == L'9');
    CHECK(buf[0] == L'0' && buf[512] == L'0' && !buf[600]);
    CHECK(swprintf(buf, 4, L"A%cB", 0) == 3 && !wmemcmp(buf, L"A\0B", 4));
    buf[4] = L'!';
    CHECK(swprintf(buf, 4, L"abcd") < 0 && buf[4] == L'!');
    CHECK(swprintf(NULL, 0, L"") < 0 && swprintf(buf, 1, L"") == 0 && !*buf);
    CHECK(swprintf(buf, 4, L"%1000000d", 1) < 0);
    CHECK(matches(L"あ", L"%.1s", "あ\xff"));
    errno = 0;
    CHECK(swprintf(buf, 640, L"%s", "a\xc0\x80") < 0 && errno == EILSEQ);
    errno = 0;
    CHECK(swprintf(buf, 640, L"%8s", "\xe2\x82") < 0 && errno == EILSEQ);

    FILE *f = tmpfile();
    CHECK(f && fwide(f, 0) == 0 && fwprintf(f, L"") == 0 && fwide(f, 0) > 0);
    CHECK(fwprintf(f, L"速度:%s%n", "🙂", &n) == 4 && n == 4);
    CHECK(write_to(f, L" %04d\n", 23) == 6);
    CHECK(fflush(f) == 0 && !fseek(f, 0, SEEK_SET));
    CHECK(fgetws(buf, 640, f) && !wcscmp(buf, L"速度:🙂 0023\n"));
    CHECK(!fclose(f));
    CHECK(wprintf(L"") == 0 && fwide(stdout, 0) > 0);
    CHECK(write_to(NULL, L"%.0s", "unused") == 0);
    return 0;
}
