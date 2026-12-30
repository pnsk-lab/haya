#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define CHECK(e) do { if (!(e)) return __LINE__; } while (0)

static int from_string(const wchar_t *s, const wchar_t *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int result = vswscanf(s, fmt, ap);
    va_end(ap);
    return result;
}

static int from_file(FILE *f, const wchar_t *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int result = vfwscanf(f, fmt, ap);
    va_end(ap);
    return result;
}

int main(void) {
    CHECK(setlocale(LC_CTYPE, "C.UTF-8"));
    int n = -1, i = 0;
    unsigned u, v;
    signed char small;
    unsigned short h;
    long long big;
    size_t z;
    void *p = NULL;
    CHECK(from_string(L"  -0x13/075/AB/23/65535/-255/37/0x123!", L"%i/%o/%x/%hhd/%hu/%lld/%zu/%p%n",
                      &i, &u, &v, &small, &h, &big, &z, &p, &n) == 8);
    CHECK(i == -19 && u == 61 && v == 171 && small == 23 && h == 65535);
    CHECK(big == -255 && z == 37 && p == (void *)0x123 && n == 37);
    CHECK(swscanf(L"12% 345", L"%d%% %2d%hhd", &i, &n, &small) == 3);
    CHECK(i == 12 && n == 34 && small == 5);

    wchar_t c, wide[24];
    char bytes[48], raw[16] = "xxxxxxxxxxxxxxx";
    CHECK(swscanf(L"  すし🐈界", L"%2s%n%lc%lc", bytes, &n, &c, wide) == 3);
    CHECK(!strcmp(bytes, "すし") && n == 4 && c == L'🐈' && *wide == L'界');
    CHECK(swscanf(L"🍊ñz", L"%2c%n%lc", raw, &n, &c) == 2);
    CHECK(!memcmp(raw, "🍊ñ", 6) && raw[6] == 'x' && n == 2 && c == 'z');
    CHECK(swscanf(L"名=一二三 山!", L"名=%3ls %1l[^!]%n%lc", wide, wide + 5, &n, &c) == 3);
    CHECK(!wcscmp(wide, L"一二三") && !wcscmp(wide + 5, L"山") && n == 7 && c == '!');
    CHECK(swscanf(L"]-]abcあいう海", L"%3l[]-]%*[a-z]%[あ-お]%lc", wide, bytes, &c) == 3);
    CHECK(!wcscmp(wide, L"]-]") && !strcmp(bytes, "あいう") && c == L'海');
    CHECK(swscanf(L"海", L"%l[山]", wide) == 0);
    CHECK(swscanf(L"é星?42", L"%2l[^?]%hhn?%d", wide, &small, &i) == 2);
    CHECK(!wcscmp(wide, L"é星") && small == 2 && i == 42);
    CHECK(swscanf(L"   ", L"%s", bytes) == EOF);
    CHECK(swscanf(L"", L"%lc", &c) == EOF);
    CHECK(swscanf(L" 7", L"%d%ls", &i, wide) == 1 && i == 7);
    CHECK(swscanf(L"猫42", L"%*lc%n%d", &n, &i) == 1 && n == 1 && i == 42);

    float x;
    double y;
    long double t;
    CHECK(swscanf(L"-0.5雪0x1.8p3 別 125e-2?", L"%f雪%la %*s%Lf%lc", &x, &y, &t, &c) == 4);
    CHECK(x == -.5f && y == 12.0 && t == 1.25L && c == '?');
    wchar_t number[260];
    wmemset(number, '0', 259);
    wmemcpy(number, L"2.5", 3);
    number[259] = 0;
    CHECK(swscanf(number, L"%lf%n", &y, &n) == 1 && y == 2.5 && n == 259);

    FILE *f = tmpfile();
    CHECK(f && fputws(L"31月 分割=🐟魚 9", f) >= 0 && !fseek(f, 0, SEEK_SET));
    CHECK(fwscanf(f, L"%d", &i) == 1 && i == 31);
    CHECK(fwscanf(f, L"%d", &i) == 0 && fgetwc(f) == L'月');
    CHECK(from_file(f, L" %l[^=]=%s%n", wide, bytes, &n) == 2);
    CHECK(!wcscmp(wide, L"分割") && !strcmp(bytes, "🐟魚") && n == 6);
    CHECK(fwscanf(f, L"%d", &i) == 1 && i == 9);
    CHECK(fwscanf(f, L"%lc", &c) == EOF && feof(f) && !ferror(f));
    CHECK(!fclose(f));

    /* A stream can contain embedded wide NULs; %c writes no terminator. */
    f = tmpfile();
    CHECK(f && fputwc(0, f) == 0 && fputwc(L'🐟', f) == L'🐟');
    rewind(f);
    memset(raw, 'x', sizeof raw);
    CHECK(fwscanf(f, L"%2c%n", raw, &n) == 1 && n == 2);
    CHECK(!raw[0] && !memcmp(raw + 1, "🐟", 4) && raw[5] == 'x');
    CHECK(!fclose(f));
    return 0;
}
