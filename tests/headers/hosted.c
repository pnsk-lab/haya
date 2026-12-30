#include <locale.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdnoreturn.h>
#include <string.h>
#include <time.h>
#include <uchar.h>
#include <wchar.h>
#include <wctype.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)
static jmp_buf state;
static noreturn void jump(void) { longjmp(state, 42); }

int main(void) {
    CHECK(stdin && stdout && stderr);
    CHECK(setlocale(LC_ALL, "C") && localeconv()->decimal_point[0] == '.');
    CHECK(wcslen(L"日本語") == 3 && towupper(L'a') == L'A');
    mbstate_t mb = {0};
    char32_t u;
    CHECK(mbrtoc32(&u, "A", 1, &mb) == 1 && u == U'A');
    char buf[32];
    CHECK(c32rtomb(buf, u, &mb) == 1 && buf[0] == 'A');

    time_t time0 = 0;
    struct tm tm;
    CHECK(gmtime_r(&time0, &tm));
    CHECK(strftime(buf, sizeof buf, "%Y-%m-%d", &tm) == 10);
    CHECK(!strcmp(buf, "1970-01-01"));

    sigset_t mask;
    CHECK(sigemptyset(&mask) == 0 && sigaddset(&mask, SIGUSR1) == 0);
    CHECK(sigismember(&mask, SIGUSR1) == 1 && sigismember(&mask, SIGINT) == 0);
    switch (setjmp(state)) {
    case 0: jump();
    case 42: return 0;
    default: return __LINE__;
    }
}
