#include <errno.h>
#include <locale.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <wchar.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

int main(void) {
    CHECK(setlocale(LC_CTYPE, "C.UTF-8"));
    FILE *f = tmpfile();
    CHECK(f && fwide(f, 0) == 0);
    char buf[4]; /* Both é and 🚀 straddle read-buffer boundaries. */
    CHECK(setvbuf(f, buf, _IOFBF, sizeof buf) == 0 && !fwide(f, 0));
    CHECK(fputwc(L'風', f) == L'風' && fwide(f, 0) > 0);
    CHECK(fputws(L"é🚀\n水", f) >= 0);
    CHECK(putwc(0, f) == 0 && putwc(L'Z', f) == L'Z');
    CHECK(!fflush(f) && fwide(f, -1) > 0);

    const char expected[] = "風é🚀\n水\0Z";
    char bytes[sizeof expected];
    CHECK(ftell(f) == (long)sizeof expected - 1);
    CHECK(pread(fileno(f), bytes, sizeof bytes, 0) == (long)sizeof expected - 1);
    CHECK(!memcmp(bytes, expected, sizeof expected - 1));

    rewind(f);
    CHECK(fwide(f, 0) > 0 && getwc(f) == L'風' && ftell(f) == 3);
    fpos_t after_first;
    CHECK(!fgetpos(f, &after_first));
    CHECK(fgetwc(f) == L'é' && fgetwc(f) == L'🚀');
    CHECK(ungetwc(L'🚀', f) == L'🚀');
    CHECK(getwc(f) == L'🚀' && getwc(f) == L'\n');
    CHECK(!fsetpos(f, &after_first) && ftell(f) == 3);
    wchar_t line[8];
    CHECK(fgetws(line, 3, f) == line && !wcscmp(line, L"é🚀"));
    CHECK(fgetws(line, 8, f) == line && !wcscmp(line, L"\n"));
    CHECK(fgetwc(f) == L'水' && fgetwc(f) == 0 && fgetwc(f) == L'Z');
    CHECK(getwc(f) == WEOF && feof(f) && !ferror(f));
    CHECK(ungetwc(L'Z', f) == L'Z' && !feof(f) && fgetwc(f) == L'Z');
    CHECK(ungetwc(WEOF, f) == WEOF && fgetws(line, 8, f) == NULL);
    CHECK(freopen(NULL, "rb+", f) == f && fwide(f, 0) == 0);
    CHECK(fgetc(f) == (unsigned char)expected[0] && fwide(f, 1) < 0);
    CHECK(fclose(f) == 0);

    /* File descriptor writes leave the FILE unoriented. */
    f = tmpfile();
    CHECK(f && write(fileno(f), "\xe3\x81", 2) == 2);
    rewind(f);
    CHECK(!fwide(f, 0) && fwide(f, 1) > 0);
    errno = 0;
    CHECK(fgetwc(f) == WEOF && ferror(f) && errno == EILSEQ);
    CHECK(!fclose(f));

    f = tmpfile();
    CHECK(f && fwide(f, -1) < 0 && fwide(f, 1) < 0);
    CHECK(fclose(f) == 0);
    return 0;
}
