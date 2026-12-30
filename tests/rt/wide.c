#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <inttypes.h>
#include <locale.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <uchar.h>
#include <wchar.h>
#include <wctype.h>

#define CHECK(test) do { if (!(test)) return __LINE__; } while (0)
#define INVALID ((size_t)-1)
#define MORE ((size_t)-2)

int main(void) {
    CHECK(setlocale(LC_ALL, "C") && !strcmp(localeconv()->decimal_point, "."));
    CHECK(!iswalpha(L'速') && !iswcntrl(WEOF));
    CHECK(iswctype('f', wctype("xdigit")) && !wctype("unknown"));
    CHECK(towctrans('q', wctrans("toupper")) == 'Q' && towlower(WEOF) == WEOF);
    CHECK(setlocale(LC_CTYPE, "C.UTF-8") && MB_CUR_MAX >= 4);
    CHECK(btowc('x') == 'x' && btowc(0xc3) == WEOF && wctob(0xe9) < 0);

    const char *text = "Aé速🙂";
    const wchar_t *wide = L"Aé速🙂";
    wchar_t w[24];
    char buf[32];
    CHECK(mbstowcs(NULL, text, 0) == 4 && wcstombs(NULL, wide, 0) == 10);
    CHECK(mbstowcs(w, text, 5) == 4 && !wcscmp(w, wide));
    CHECK(wcstombs(buf, w, 11) == 10 && !strcmp(buf, text));
    CHECK(mbtowc(w, text + 3, 3) == 3 && *w == L'速' && mblen(text + 1, 2) == 2);
    CHECK(wctomb(buf, *w) == 3 && !memcmp(buf, text + 3, 3));

    /* Stop in a character, then resume in a fresh call. Counting leaves
       both the cursor and the incomplete state untouched. */
    mbstate_t st = {0};
    const char *p = text;
    CHECK(mbsnrtowcs(w, &p, 4, 5, &st) == 2 && p == text + 4 && !mbsinit(&st));
    CHECK(mbsrtowcs(NULL, &p, 0, &st) == 2 && p == text + 4 && !mbsinit(&st));
    CHECK(mbsrtowcs(w + 2, &p, 3, &st) == 2 && !p && mbsinit(&st));
    CHECK(!wcscmp(w, wide));
    const wchar_t *q = w;
    memset(buf, '!', sizeof buf);
    CHECK(wcsrtombs(buf, &q, 5, &st) == 3 && q == w + 2 && buf[3] == '!');
    CHECK(wcsnrtombs(buf + 3, &q, 2, 7, &st) == 7 && q == w + 4 && buf[10] == '!');
    CHECK(wcsrtombs(buf + 10, &q, 1, &st) == 0 && !q && !strcmp(buf, text));

    char16_t hi, lo;
    char32_t cp;
    CHECK(mbrtoc16(&hi, text + 6, 1, &st) == MORE && !mbsinit(&st));
    CHECK(mbrtoc16(&hi, text + 7, 3, &st) == 3 && hi == 0xd83d && !mbsinit(&st));
    CHECK(mbrtoc16(&lo, "", 0, &st) == (size_t)-3 && lo == 0xde42 && mbsinit(&st));
    CHECK(c16rtomb(buf, hi, &st) == 0 && !mbsinit(&st));
    CHECK(c16rtomb(buf, lo, &st) == 4 && !memcmp(buf, text + 6, 4) && mbsinit(&st));
    CHECK(mbrtoc32(&cp, buf, 4, &st) == 4 && cp == 0x1f642);
    CHECK(c32rtomb(buf, 0x10ffff, &st) == 4 && !memcmp(buf, "\xf4\x8f\xbf\xbf", 4));
    CHECK(mbrtowc(NULL, "", 0, &st) == MORE && mbrlen("", 1, &st) == 0);
    CHECK(wcrtomb(NULL, 0, &st) == 1 && mbsinit(&st));

    const char *bad[] = {"\x80", "\xc0\x80", "\xe0\x9f\xbf", "\xed\xa0\x80",
                         "\xf0\x8f\xbf\xbf", "\xc3!", "\xe2\x82"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        mbstate_t badstate = {0};
        errno = 0;
        CHECK(mbrtowc(w, bad[i], strlen(bad[i]) + 1, &badstate) == INVALID);
        CHECK(errno == EILSEQ);
    }
    errno = 0;
    CHECK(wcrtomb(buf, 0xd800, &st) == INVALID && errno == EILSEQ);
    errno = 0;
    CHECK(c16rtomb(buf, lo, NULL) == INVALID && errno == EILSEQ);
    p = "a\xff";
    CHECK(mbstowcs(w, p, 3) == INVALID && w[0] == 'a');

    wmemset(w, L'X', 24);
    CHECK(wcpncpy(w, wide, 6) == w + 4 && !w[4] && !w[5] && w[6] == 'X');
    CHECK(wmemmove(w + 1, w, 5) == w + 1 && !wcscmp(w, L"AAé速🙂"));
    CHECK(wmemchr(w, 0, 6) == w + 5 && wcsrchr(w, 'A') == w + 1);
    CHECK(wcsstr(w, L"é速") == w + 2 && wcschr(w, 0) == w + 5);
    CHECK(wcsspn(w, L"éA") == 3 && wcspbrk(w, L"🙂") == w + 4);
    CHECK(wcsncat(wcscat(w, L":"), L"ok?", 2) == w && !wcscmp(w + 5, L":ok"));
    wchar_t *save;
    CHECK(wcstok(w, L":A", &save) == w + 2 && !wcscmp(w + 2, L"é速🙂"));
    CHECK(!wcscasecmp(wcstok(NULL, L":A", &save), L"OK"));
    CHECK(!wcstok(NULL, L":A", &save));
    wchar_t *duplicate = wcsdup(wide);
    CHECK(duplicate && wcslen(duplicate) == 4 && !wmemcmp(duplicate, wide, 5));
    free(duplicate);

    wchar_t *end;
    CHECK(wcstol(L" -0x20速", &end, 0) == -32 && *end == L'速');
    CHECK(wcstod(L"0x1.2p3!", &end) == 9.0 && *end == '!');
    wchar_t number[200];
    wmemset(number, ' ', 180);
    wcscpy(number + 180, L"23.5");
    CHECK(wcstold(number, &end) == 23.5L && end == number + 184);
    CHECK(wcstoimax(L"-17", NULL, 8) == -15 && wcstoumax(L"f", NULL, 16) == 15);

    struct tm date = {.tm_year = 124, .tm_mon = 1, .tm_mday = 29};
    CHECK(wcsftime(w, 12, L"%Y年%m月%d日", &date) == 11 && !wcscmp(w, L"2024年02月29日"));
    CHECK(wcsftime(w, 11, L"%Y年%m月%d日", &date) == 0);
    return 0;
}
