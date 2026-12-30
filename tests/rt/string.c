#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define CHECK(test) do { if (!(test)) return __LINE__; } while (0)

int main(void) {
    /* Both ends of a word transfer can overlap at any byte offset. */
    unsigned char a[96], ref[96];
    for (int shift = -12; shift <= 12; shift++) {
        for (int n = 0; n <= 64; n++) {
            for (int i = 0; i < 96; i++)
                a[i] = ref[i] = (unsigned char)i;
            for (int i = 0; i < n; i++)
                ref[16 + shift + i] = (unsigned char)(16 + i);
            CHECK(memmove(a + 16 + shift, a + 16, n) == a + 16 + shift);
            CHECK(!memcmp(a, ref, sizeof(a)));
        }
    }

    /* Catch word scans and small copies that cross a protected page. */
    size_t page = sysconf(_SC_PAGESIZE);
    char *base = mmap(NULL, page * 2, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(base != MAP_FAILED);
    CHECK(mprotect(base + page, page, PROT_NONE) == 0);
    char copy[4096];
    CHECK(sizeof(copy) <= page);
    for (size_t n = 1; n <= sizeof(copy); n += n < 128 ? 1 : 127) {
        char *s = base + page - n;
        memset(s, 'q', n);
        CHECK(memchr(s, 0, n) == NULL && memrchr(s, 0, n) == NULL);
        s[n - 1] = 0;
        CHECK(strlen(s) == n - 1 && strnlen(s, n) == n - 1);
        CHECK(memchr(s, 0, n) == s + n - 1);
        CHECK(memcpy(copy, s, n) == copy && !memcmp(copy, s, n));
        CHECK(!strcmp(copy, s));
        memset(copy, 0, n);
        for (size_t j = 0; j < n; j++)
            CHECK(copy[j] == 0);
    }
    CHECK(!munmap(base, page * 2));

    char data[] = "1\0x\1y\0x\1z";
    CHECK(memmem(data, sizeof(data), "\0x\1z", 4) == data + 5);
    char text[] = "aBaBaBaBaBaBaBaBaBaBaBaBaBx";
    CHECK(strcasestr(text, "bababababababababx") == text + 9);
    CHECK(!strstr(text, "aBaBaBaBaBaBaBaBaBaBaBaBaBy"));
    CHECK(strcmp("\xff", "Z") > 0);
    CHECK(strverscmp("file9", "file10") < 0);
    CHECK(strverscmp("v000", "v00") < 0);

    char path[] = "src//lib,file.c", *next = path;
    CHECK(!strcmp(strsep(&next, "/,"), "src"));
    CHECK(!strcmp(strsep(&next, "/,"), ""));
    CHECK(!strcmp(strtok_r(next, ",", &next), "lib"));
    CHECK(!strcmp(strtok_r(NULL, ",", &next), "file.c"));
    CHECK(!strtok_r(NULL, ",", &next));
    char buf[8];
    CHECK(strlcpy(buf, "abc", sizeof(buf)) == 3);
    CHECK(strlcat(buf, "defgh", sizeof(buf)) == 8 && !strcmp(buf, "abcdefg"));
    CHECK(!strcmp(strerror(ENOENT), "No such file or directory"));

    CHECK(!isalpha(-1) && !iscntrl(-1) && toupper(-1) == -1);
    CHECK(isalpha('Z') && isxdigit('F') && !isxdigit('G'));
    CHECK(isgraph('_') && isblank('\t') && !isblank('\n') && isspace('\n'));
    CHECK(!isalpha(255) && tolower('A') == 'a');
    wchar_t w[4];
    CHECK(mbstowcs(w, "abc", 4) == 3 && w[2] == 'c' && !w[3]);
    CHECK(wcstombs(buf, w, 4) == 3 && !strcmp(buf, "abc"));
    errno = 0;
    CHECK(mbstowcs(w, "\xff", 4) == (size_t)-1 && errno == EILSEQ);
    return 0;
}
