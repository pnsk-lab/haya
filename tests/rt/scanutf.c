#include <errno.h>
#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <wchar.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

static int scan_text(const char *str, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsscanf(str, fmt, ap);
    va_end(ap);
    return n;
}

int main(void) {
    CHECK(setlocale(LC_CTYPE, "C.UTF-8"));
    wchar_t word[8], c;
    int n = -1, m = -1;
    char tail;
    CHECK(sscanf("  猫😀é!", "%2ls%n%lc%n%c", word, &n, &c, &m, &tail) == 3);
    CHECK(!wcscmp(word, L"猫😀") && n == 9 && c == L'é' && m == 11 && tail == '!');
    word[2] = L'X';
    CHECK(sscanf("λ水空", "%2lc%n%lc", word, &n, &c) == 2);
    CHECK(word[0] == L'λ' && word[1] == L'水' && word[2] == L'X');
    CHECK(n == 5 && c == L'空');
    CHECK(scan_text("🚀月! 星", "%*2lc%n%c %ls", &n, &tail, word) == 2);
    CHECK(n == 7 && tail == '!' && !wcscmp(word, L"星"));
    CHECK(sscanf("見本:42", "%7l[^:]%n:%d", word, &n, &m) == 2);
    CHECK(!wcscmp(word, L"見本") && n == 6 && m == 42);
    CHECK(sscanf("あいう空", "%7l[あ-ん]%n%lc", word, &n, &c) == 2);
    CHECK(!wcscmp(word, L"あいう") && n == 9 && c == L'空');

    FILE *f = tmpfile();
    char buf[2];
    CHECK(f && !setvbuf(f, buf, _IOFBF, sizeof buf));
    CHECK(fputs("文字🌳風!", f) >= 0 && !fseek(f, 0, SEEK_SET));
    CHECK(fscanf(f, "%7l[^🌳]%n", word, &n) == 1);
    CHECK(!wcscmp(word, L"文字") && n == 6 && ftell(f) == 6);
    CHECK(fwide(f, 0) < 0 && fscanf(f, "%lc%n", &c, &m) == 1);
    CHECK(c == L'🌳' && m == 4 && ftell(f) == 10);
    CHECK(fscanf(f, "%1ls%n", word, &n) == 1 && !wcscmp(word, L"風"));
    CHECK(n == 3 && fgetc(f) == '!' && fgetc(f) == EOF && feof(f));
    CHECK(!fclose(f));

    errno = 0;
    CHECK(sscanf("\xf0\x9f", "%lc", &c) <= 0 && errno == EILSEQ);
    errno = 0;
    CHECK(sscanf("\xc0\x80", "%ls", word) <= 0 && errno == EILSEQ);
    return 0;
}
