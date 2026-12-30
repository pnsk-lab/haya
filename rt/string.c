/* Byte strings and memory operations for the standalone Linux x86-64
   runtime. Locale-sensitive functions use the C locale. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef unsigned char Byte;

/* x86-64 accepts unaligned loads. The packed, alias-safe members let us
   operate on eight arbitrary bytes at a time without requiring alignment.
   Never read outside the supplied length, even on the last iteration. */
typedef struct __attribute__((may_alias)) { Byte bytes[1024]; } Block;
typedef struct __attribute__((packed, may_alias)) { uint64_t v; } Word;
typedef struct __attribute__((packed, may_alias)) { uint32_t v; } Half;
typedef struct __attribute__((packed, may_alias)) { uint16_t v; } Pair;
#define WORD(p) (((Word *)(p))->v)
#define HALF(p) (((Half *)(p))->v)
#define PAIR(p) (((Pair *)(p))->v)
#define ONES UINT64_C(0x0101010101010101)
#define HIGHS UINT64_C(0x8080808080808080)
#define HAS_ZERO(x) (((x) - ONES) & ~(x) & HIGHS)

/* Haya lowers a fixed-size aggregate copy to an inline rep movsb. Use
   that path only on Haya, since a compiler that emits a call to memcpy
   here would recurse. */
void *memcpy(void *dst, const void *src, size_t n) {
    Byte *d = dst;
    const Byte *s = src;
#ifdef __HAYA__
    while (n >= sizeof(Block)) {
        *(Block *)d = *(const Block *)s;
        d += sizeof(Block);
        s += sizeof(Block);
        n -= sizeof(Block);
    }
#endif
    while (n >= 32) {
        WORD(d) = WORD(s);
        WORD(d + 8) = WORD(s + 8);
        WORD(d + 16) = WORD(s + 16);
        WORD(d + 24) = WORD(s + 24);
        d += 32;
        s += 32;
        n -= 32;
    }
    while (n >= 8) {
        WORD(d) = WORD(s);
        d += 8;
        s += 8;
        n -= 8;
    }
    if (n & 4) {
        HALF(d) = HALF(s);
        d += 4;
        s += 4;
    }
    if (n & 2) {
        PAIR(d) = PAIR(s);
        d += 2;
        s += 2;
    }
    if (n & 1)
        *d = *s;
    return dst;
}

void *mempcpy(void *dst, const void *src, size_t n) {
    memcpy(dst, src, n);
    return (Byte *)dst + n;
}

/* For overlapping ranges use separate full expressions for word loads
   and stores, traversing the source from the end that will not be clobbered. */
void *memmove(void *dst, const void *src, size_t n) {
    if (!n || dst == src)
        return dst;
    Byte *d = dst;
    const Byte *s = src;
    if ((uintptr_t)d > (uintptr_t)s) {
        if ((uintptr_t)d - (uintptr_t)s >= n)
            return memcpy(dst, src, n);
        while (n >= 8) {
            n -= 8;
            uint64_t word = WORD(s + n);
            WORD(d + n) = word;
        }
        while (n) {
            n--;
            d[n] = s[n];
        }
    } else {
        if ((uintptr_t)s - (uintptr_t)d >= n)
            return memcpy(dst, src, n);
        while (n >= 8) {
            uint64_t word = WORD(s);
            WORD(d) = word;
            d += 8;
            s += 8;
            n -= 8;
        }
        while (n--)
            *d++ = *s++;
    }
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    Byte *d = dst;
    uint64_t fill = ONES * (Byte)c;
#ifdef __HAYA__
    if (!fill) {
        static const Block empty;
        while (n >= sizeof(Block)) {
            *(Block *)d = empty;
            d += sizeof(Block);
            n -= sizeof(Block);
        }
    }
#endif
    while (n >= 32) {
        WORD(d) = fill;
        WORD(d + 8) = fill;
        WORD(d + 16) = fill;
        WORD(d + 24) = fill;
        d += 32;
        n -= 32;
    }
    while (n >= 8) {
        WORD(d) = fill;
        d += 8;
        n -= 8;
    }
    if (n & 4) {
        HALF(d) = (uint32_t)fill;
        d += 4;
    }
    if (n & 2) {
        PAIR(d) = (uint16_t)fill;
        d += 2;
    }
    if (n & 1)
        *d = (Byte)c;
    return dst;
}

void bzero(void *dst, size_t n) { memset(dst, 0, n); }
void bcopy(const void *src, void *dst, size_t n) { memmove(dst, src, n); }

void explicit_bzero(void *dst, size_t n) {
    volatile Byte *d = dst;
    while (n--)
        *d++ = 0;
}

int memcmp(const void *a, const void *b, size_t n) {
    const Byte *x = a, *y = b;
    while (n >= 8) {
        uint64_t diff = WORD(x) ^ WORD(y);
        if (diff) {
            int k = __builtin_ctzll(diff) >> 3;
            return x[k] - y[k];
        }
        x += 8;
        y += 8;
        n -= 8;
    }
    if (n & 4) {
        uint32_t diff = HALF(x) ^ HALF(y);
        if (diff) {
            int k = __builtin_ctz(diff) >> 3;
            return x[k] - y[k];
        }
        x += 4;
        y += 4;
    }
    if (n & 2) {
        if (PAIR(x) != PAIR(y))
            return *x != *y ? *x - *y : x[1] - y[1];
        x += 2;
        y += 2;
    }
    return n & 1 ? *x - *y : 0;
}

int bcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }

void *memchr(const void *buf, int c, size_t n) {
    const Byte *p = buf;
    uint64_t mask = ONES * (Byte)c;
    /* With a large upper bound, stop at an early match even when the
       next page is inaccessible. Align blocks before crossing a page. */
    if (n > 4096 - ((uintptr_t)p & 4095)) {
        while ((uintptr_t)p & 31) {
            if (*p == (Byte)c)
                return (void *)p;
            p++;
            n--;
        }
    }
    while (n >= 32) {
        uint64_t w0 = WORD(p) ^ mask;
        uint64_t w1 = WORD(p + 8) ^ mask;
        uint64_t w2 = WORD(p + 16) ^ mask;
        uint64_t w3 = WORD(p + 24) ^ mask;
        if (HAS_ZERO(w0) | HAS_ZERO(w1) | HAS_ZERO(w2) | HAS_ZERO(w3))
            break;
        p += 32;
        n -= 32;
    }
    while (n >= 8) {
        uint64_t diff = WORD(p) ^ mask;
        /* A borrow into the next byte can mark it too, but can never
           precede the first zero in this little-endian word. */
        uint64_t hits = HAS_ZERO(diff);
        if (hits)
            return (void *)(p + (__builtin_ctzll(hits) >> 3));
        p += 8;
        n -= 8;
    }
    while (n--) {
        if (*p == (Byte)c)
            return (void *)p;
        p++;
    }
    return NULL;
}

void *memrchr(const void *buf, int c, size_t n) {
    const Byte *p = buf;
    uint64_t mask = ONES * (Byte)c;
    while (n >= 8) {
        uint64_t diff = WORD(p + n - 8) ^ mask;
        if (HAS_ZERO(diff))
            break;
        n -= 8;
    }
    while (n)
        if (p[--n] == (Byte)c)
            return (void *)(p + n);
    return NULL;
}

void *rawmemchr(const void *buf, int c) {
    const Byte *p = buf;
    while (*p != (Byte)c)
        p++;
    return (void *)p;
}

void *memccpy(void *dst, const void *src, int c, size_t n) {
    const Byte *match = memchr(src, c, n);
    if (!match) {
        memcpy(dst, src, n);
        return NULL;
    }
    return mempcpy(dst, src, (size_t)(match - (const Byte *)src) + 1);
}

int ffsll(long long x) { return x ? 1 + __builtin_ctzll((unsigned long long)x) : 0; }
int ffsl(long x) { return ffsll(x); }
int ffs(int x) { return ffsll(x); }

/* Unbounded string scans stop exactly at the terminator. */
size_t strlen(const char *s) {
    const char *p = s;
    while (p[0] && p[1] && p[2] && p[3])
        p += 4;
    while (*p)
        p++;
    return (size_t)(p - s);
}

size_t strnlen(const char *s, size_t n) {
    size_t i = 0;
    while (i < n && s[i])
        i++;
    return i;
}

char *stpcpy(char *dst, const char *src) {
    while ((*dst = *src)) {
        dst++;
        src++;
    }
    return dst;
}

char *strcpy(char *dst, const char *src) {
    stpcpy(dst, src);
    return dst;
}

char *stpncpy(char *dst, const char *src, size_t n) {
    while (n && *src) {
        *dst++ = *src++;
        n--;
    }
    if (n)
        memset(dst, 0, n);
    return dst;
}

char *strncpy(char *dst, const char *src, size_t n) {
    stpncpy(dst, src, n);
    return dst;
}

char *strcat(char *dst, const char *src) {
    stpcpy(dst + strlen(dst), src);
    return dst;
}

char *strncat(char *dst, const char *src, size_t n) {
    char *p = dst + strlen(dst);
    while (n-- && *src)
        *p++ = *src++;
    *p = 0;
    return dst;
}

size_t strlcpy(char *dst, const char *src, size_t n) {
    size_t len = strlen(src);
    if (n) {
        size_t k = len < n ? len : n - 1;
        memcpy(dst, src, k);
        dst[k] = 0;
    }
    return len;
}

size_t strlcat(char *dst, const char *src, size_t n) {
    size_t used = strnlen(dst, n);
    if (used == n)
        return n + strlen(src);
    return used + strlcpy(dst + used, src, n - used);
}

char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    return p ? memcpy(p, s, n) : NULL;
}

char *strndup(const char *s, size_t n) {
    size_t size = strnlen(s, n);
    char *p = malloc(size + 1);
    if (p) {
        memcpy(p, s, size);
        p[size] = 0;
    }
    return p;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) {
        if (!a[1] || a[1] != b[1])
            return (Byte)a[1] - (Byte)b[1];
        if (!a[2] || a[2] != b[2])
            return (Byte)a[2] - (Byte)b[2];
        if (!a[3] || a[3] != b[3])
            return (Byte)a[3] - (Byte)b[3];
        a += 4;
        b += 4;
    }
    return (Byte)*a - (Byte)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    while (n--) {
        if (!*a || *a != *b)
            return (Byte)*a - (Byte)*b;
        a++;
        b++;
    }
    return 0;
}

static int fold(Byte c) {
    return (unsigned)c - 'A' < 26 ? c + 32 : c;
}

int strncasecmp(const char *a, const char *b, size_t n) {
    while (n--) {
        int diff = fold((Byte)*a) - fold((Byte)*b);
        if (diff || !*a)
            return diff;
        a++;
        b++;
    }
    return 0;
}

int strcasecmp(const char *a, const char *b) {
    return strncasecmp(a, b, SIZE_MAX);
}

int strcasecmp_l(const char *a, const char *b, locale_t loc) {
    (void)loc;
    return strcasecmp(a, b);
}

int strncasecmp_l(const char *a, const char *b, size_t n, locale_t loc) {
    (void)loc;
    return strncasecmp(a, b, n);
}

int strcoll(const char *a, const char *b) { return strcmp(a, b); }

int strcoll_l(const char *a, const char *b, locale_t loc) {
    (void)loc;
    return strcmp(a, b);
}

size_t strxfrm(char *dst, const char *src, size_t n) {
    size_t len = strlen(src);
    if (n)
        memcpy(dst, src, n > len ? len + 1 : n);
    return len;
}

size_t strxfrm_l(char *dst, const char *src, size_t n, locale_t loc) {
    (void)loc;
    return strxfrm(dst, src, n);
}

char *strchrnul(const char *s, int c) {
    while (*s && *s != (char)c)
        s++;
    return (char *)s;
}

char *strchr(const char *s, int c) {
    char *p = strchrnul(s, c);
    return *p == (char)c ? p : NULL;
}

char *strrchr(const char *s, int c) {
    const char *match = NULL;
    do {
        if (*s == (char)c)
            match = s;
    } while (*s++);
    return (char *)match;
}

char *index(const char *s, int c) { return strchr(s, c); }
char *rindex(const char *s, int c) { return strrchr(s, c); }

/* Small delimiter sets are common, especially a single slash or space.
   Larger sets need only a 256-bit membership table. */
static size_t span(const char *s, const char *set, int accept) {
    const Byte *p = (const Byte *)s;
    if (!*set)
        return accept ? 0 : strlen(s);
    if (!set[1]) {
        if (!accept)
            return (size_t)(strchrnul(s, *set) - s);
        while (*p == (Byte)*set)
            p++;
    } else {
        uint64_t bits[4] = {0};
        while (*set) {
            unsigned c = (Byte)*set++;
            bits[c >> 6] |= UINT64_C(1) << (c & 63);
        }
        while (*p && (int)((bits[*p >> 6] >> (*p & 63)) & 1) == accept)
            p++;
    }
    return (size_t)(p - (const Byte *)s);
}

size_t strspn(const char *s, const char *set) { return span(s, set, 1); }
size_t strcspn(const char *s, const char *set) { return span(s, set, 0); }

char *strpbrk(const char *s, const char *set) {
    s += strcspn(s, set);
    return *s ? (char *)s : NULL;
}

char *strsep(char **next, const char *set) {
    char *s = *next;
    if (!s)
        return NULL;
    char *end = s + strcspn(s, set);
    if (*end) {
        *end = 0;
        *next = end + 1;
    } else {
        *next = NULL;
    }
    return s;
}

char *strtok_r(char *s, const char *set, char **next) {
    if (!s)
        s = *next;
    if (!s)
        return NULL;
    s += strspn(s, set);
    *next = s;
    if (!*s)
        return NULL;
    char *end = s + strcspn(s, set);
    if (*end)
        *end++ = 0;
    *next = end;
    return s;
}

char *strtok(char *s, const char *set) {
    static char *next;
    return strtok_r(s, set, &next);
}

/* Two-way substring search. A critical split makes every failed
   right-half comparison skip at least the verified run plus one.
   For periodic needles retain the overlap after a shift. */
static int key(Byte b, int nocase) { return nocase ? fold(b) : b; }

static size_t critical(const Byte *s, size_t n, int reverse, int nocase,
                       size_t *period) {
    size_t best = 0, other = 1, same = 0, step = 1;
    while (other + same < n) {
        int a = key(s[best + same], nocase);
        int b = key(s[other + same], nocase);
        if (a == b) {
            if (++same == step) {
                other += step;
                same = 0;
            }
        } else if ((a > b) != reverse) {
            other += same + 1;
            same = 0;
            step = other - best;
        } else {
            best = other++;
            same = 0;
            step = 1;
        }
    }
    *period = step;
    return best;
}

static void *search(const Byte *s, size_t n, const Byte *pat, size_t m, int nocase) {
    if (!m)
        return (void *)s;
    if (m > n)
        return NULL;
    if (m <= 16) {
        size_t left = n - m + 1;
        int c = key(*pat, nocase);
        while (left) {
            if (!nocase) {
                const Byte *p = memchr(s, c, left);
                if (!p)
                    return NULL;
                left -= (size_t)(p - s);
                s = p;
                if (!memcmp(s + 1, pat + 1, m - 1))
                    return (void *)s;
            } else if (fold(*s) == c) {
                size_t k = 1;
                while (k < m && fold(s[k]) == fold(pat[k]))
                    k++;
                if (k == m)
                    return (void *)s;
            }
            s++;
            left--;
        }
        return NULL;
    }

    size_t period, alt;
    size_t split = critical(pat, m, 0, nocase, &period);
    size_t other = critical(pat, m, 1, nocase, &alt);
    if (other > split) {
        split = other;
        period = alt;
    }
    size_t k = 0;
    while (k < split && key(pat[k], nocase) == key(pat[k + period], nocase))
        k++;
    size_t retain = m - period;
    if (k < split) {
        period = split > m - split ? split : m - split + 1;
        retain = 0;
    }

    size_t matched = 0;
    while (n >= m) {
        size_t j = split > matched ? split : matched;
        while (j < m && key(s[j], nocase) == key(pat[j], nocase))
            j++;
        if (j == m) {
            j = split;
            while (j > matched && key(s[j - 1], nocase) == key(pat[j - 1], nocase))
                j--;
            if (j <= matched)
                return (void *)s;
            matched = retain;
            s += period;
            n -= period;
        } else {
            size_t skip = j - split + 1;
            matched = 0;
            s += skip;
            n -= skip;
        }
    }
    return NULL;
}

void *memmem(const void *s, size_t n, const void *pat, size_t m) {
    return search(s, n, pat, m, 0);
}

char *strstr(const char *s, const char *pat) {
    if (!*pat)
        return (char *)s;
    if (!pat[1])
        return strchr(s, *pat);
    return memmem(s, strlen(s), pat, strlen(pat));
}

char *strcasestr(const char *s, const char *pat) {
    return search((const Byte *)s, strlen(s), (const Byte *)pat, strlen(pat), 1);
}

static int digit(char c) { return (unsigned)c - '0' < 10; }

int strverscmp(const char *a, const char *b) {
    /* Ordinary numbers compare by digit count first, even beyond the range
       of uint64_t. A leading zero starts a fractional digit sequence. */
    enum { TEXT, NUMBER, ZEROS, FRACTION };
    int state = TEXT;
    while (*a == *b) {
        if (!*a)
            return 0;
        if (!digit(*a))
            state = TEXT;
        else if (state == TEXT)
            state = *a == '0' ? ZEROS : NUMBER;
        else if (state == ZEROS && *a != '0')
            state = FRACTION;
        a++;
        b++;
    }
    int diff = (Byte)*a - (Byte)*b;
    if (state == ZEROS && digit(*a) != digit(*b))
        return digit(*a) ? -1 : 1;
    if (state == NUMBER || (state == TEXT && digit(*a) && digit(*b) &&
                             *a != '0' && *b != '0')) {
        while (digit(*a) && digit(*b)) {
            a++;
            b++;
        }
        if (digit(*a) != digit(*b))
            return digit(*a) ? 1 : -1;
    }
    return diff;
}

/* Linux error numbers are stable on this target. Index with the symbolic
   names so the two holes in the numbering stay unmapped. */
static char *const errors[] = {
    [0] = "Success",
    [EPERM] = "Operation not permitted",
    [ENOENT] = "No such file or directory",
    [ESRCH] = "No such process",
    [EINTR] = "Interrupted system call",
    [EIO] = "Input/output error",
    [ENXIO] = "No such device or address",
    [E2BIG] = "Argument list too long",
    [ENOEXEC] = "Exec format error",
    [EBADF] = "Bad file descriptor",
    [ECHILD] = "No child processes",
    [EAGAIN] = "Resource temporarily unavailable",
    [ENOMEM] = "Cannot allocate memory",
    [EACCES] = "Permission denied",
    [EFAULT] = "Bad address",
    [ENOTBLK] = "Block device required",
    [EBUSY] = "Device or resource busy",
    [EEXIST] = "File exists",
    [EXDEV] = "Invalid cross-device link",
    [ENODEV] = "No such device",
    [ENOTDIR] = "Not a directory",
    [EISDIR] = "Is a directory",
    [EINVAL] = "Invalid argument",
    [ENFILE] = "Too many open files in system",
    [EMFILE] = "Too many open files",
    [ENOTTY] = "Inappropriate ioctl for device",
    [ETXTBSY] = "Text file busy",
    [EFBIG] = "File too large",
    [ENOSPC] = "No space left on device",
    [ESPIPE] = "Illegal seek",
    [EROFS] = "Read-only file system",
    [EMLINK] = "Too many links",
    [EPIPE] = "Broken pipe",
    [EDOM] = "Numerical argument out of domain",
    [ERANGE] = "Numerical result out of range",
    [EDEADLK] = "Resource deadlock avoided",
    [ENAMETOOLONG] = "File name too long",
    [ENOLCK] = "No locks available",
    [ENOSYS] = "Function not implemented",
    [ENOTEMPTY] = "Directory not empty",
    [ELOOP] = "Too many levels of symbolic links",
    [ENOMSG] = "No message of desired type",
    [EIDRM] = "Identifier removed",
    [ECHRNG] = "Channel number out of range",
    [EL2NSYNC] = "Level 2 not synchronized",
    [EL3HLT] = "Level 3 halted",
    [EL3RST] = "Level 3 reset",
    [ELNRNG] = "Link number out of range",
    [EUNATCH] = "Protocol driver not attached",
    [ENOCSI] = "No CSI structure available",
    [EL2HLT] = "Level 2 halted",
    [EBADE] = "Invalid exchange",
    [EBADR] = "Invalid request descriptor",
    [EXFULL] = "Exchange full",
    [ENOANO] = "No anode",
    [EBADRQC] = "Invalid request code",
    [EBADSLT] = "Invalid slot",
    [EBFONT] = "Bad font file format",
    [ENOSTR] = "Device not a stream",
    [ENODATA] = "No data available",
    [ETIME] = "Timer expired",
    [ENOSR] = "Out of streams resources",
    [ENONET] = "Machine is not on the network",
    [ENOPKG] = "Package not installed",
    [EREMOTE] = "Object is remote",
    [ENOLINK] = "Link has been severed",
    [EADV] = "Advertise error",
    [ESRMNT] = "Srmount error",
    [ECOMM] = "Communication error on send",
    [EPROTO] = "Protocol error",
    [EMULTIHOP] = "Multihop attempted",
    [EDOTDOT] = "RFS specific error",
    [EBADMSG] = "Bad message",
    [EOVERFLOW] = "Value too large for defined data type",
    [ENOTUNIQ] = "Name not unique on network",
    [EBADFD] = "File descriptor in bad state",
    [EREMCHG] = "Remote address changed",
    [ELIBACC] = "Can not access a needed shared library",
    [ELIBBAD] = "Accessing a corrupted shared library",
    [ELIBSCN] = ".lib section in a.out corrupted",
    [ELIBMAX] = "Attempting to link in too many shared libraries",
    [ELIBEXEC] = "Cannot exec a shared library directly",
    [EILSEQ] = "Invalid or incomplete multibyte or wide character",
    [ERESTART] = "Interrupted system call should be restarted",
    [ESTRPIPE] = "Streams pipe error",
    [EUSERS] = "Too many users",
    [ENOTSOCK] = "Socket operation on non-socket",
    [EDESTADDRREQ] = "Destination address required",
    [EMSGSIZE] = "Message too long",
    [EPROTOTYPE] = "Protocol wrong type for socket",
    [ENOPROTOOPT] = "Protocol not available",
    [EPROTONOSUPPORT] = "Protocol not supported",
    [ESOCKTNOSUPPORT] = "Socket type not supported",
    [EOPNOTSUPP] = "Operation not supported",
    [EPFNOSUPPORT] = "Protocol family not supported",
    [EAFNOSUPPORT] = "Address family not supported by protocol",
    [EADDRINUSE] = "Address already in use",
    [EADDRNOTAVAIL] = "Cannot assign requested address",
    [ENETDOWN] = "Network is down",
    [ENETUNREACH] = "Network is unreachable",
    [ENETRESET] = "Network dropped connection on reset",
    [ECONNABORTED] = "Software caused connection abort",
    [ECONNRESET] = "Connection reset by peer",
    [ENOBUFS] = "No buffer space available",
    [EISCONN] = "Transport endpoint is already connected",
    [ENOTCONN] = "Transport endpoint is not connected",
    [ESHUTDOWN] = "Cannot send after transport endpoint shutdown",
    [ETOOMANYREFS] = "Too many references: cannot splice",
    [ETIMEDOUT] = "Connection timed out",
    [ECONNREFUSED] = "Connection refused",
    [EHOSTDOWN] = "Host is down",
    [EHOSTUNREACH] = "No route to host",
    [EALREADY] = "Operation already in progress",
    [EINPROGRESS] = "Operation now in progress",
    [ESTALE] = "Stale file handle",
    [EUCLEAN] = "Structure needs cleaning",
    [ENOTNAM] = "Not a XENIX named type file",
    [ENAVAIL] = "No XENIX semaphores available",
    [EISNAM] = "Is a named type file",
    [EREMOTEIO] = "Remote I/O error",
    [EDQUOT] = "Disk quota exceeded",
    [ENOMEDIUM] = "No medium found",
    [EMEDIUMTYPE] = "Wrong medium type",
    [ECANCELED] = "Operation canceled",
    [ENOKEY] = "Required key not available",
    [EKEYEXPIRED] = "Key has expired",
    [EKEYREVOKED] = "Key has been revoked",
    [EKEYREJECTED] = "Key was rejected by service",
    [EOWNERDEAD] = "Owner died",
    [ENOTRECOVERABLE] = "State not recoverable",
    [ERFKILL] = "Operation not possible due to RF-kill",
    [EHWPOISON] = "Memory page has hardware error"
};

static char *numbered(char *buf, const char *prefix, int code) {
    char *p = stpcpy(buf, prefix);
    unsigned n = (unsigned)code;
    if (code < 0) {
        *p++ = '-';
        n = 0u - n;
    }
    char digits[10];
    int len = 0;
    do {
        digits[len++] = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    while (len)
        *p++ = digits[--len];
    *p = 0;
    return buf;
}

static char *known_error(int num) {
    return (unsigned)num < sizeof(errors) / sizeof(errors[0]) ? errors[num] : NULL;
}

char *strerror(int num) {
    static char buf[32];
    char *msg = known_error(num);
    return msg ? msg : numbered(buf, "Unknown error ", num);
}

char *strerror_l(int num, locale_t loc) {
    (void)loc;
    return strerror(num);
}

char *strerror_r(int num, char *buf, size_t n) {
    char *msg = known_error(num);
    if (msg)
        return msg;
    char tmp[32];
    strlcpy(buf, numbered(tmp, "Unknown error ", num), n);
    return buf;
}

int __xpg_strerror_r(int num, char *buf, size_t n) {
    char *msg = known_error(num);
    if (!msg) {
        strerror_r(num, buf, n);
        return EINVAL;
    }
    return strlcpy(buf, msg, n) >= n ? ERANGE : 0;
}

char *strsignal(int sig) {
    static char *const names[] = {
        NULL, "Hangup", "Interrupt", "Quit", "Illegal instruction",
        "Trace/breakpoint trap", "Aborted", "Bus error", "Floating point exception",
        "Killed", "User defined signal 1", "Segmentation fault", "User defined signal 2",
        "Broken pipe", "Alarm clock", "Terminated", "Stack fault", "Child exited",
        "Continued", "Stopped (signal)", "Stopped", "Stopped (tty input)",
        "Stopped (tty output)", "Urgent I/O condition", "CPU time limit exceeded",
        "File size limit exceeded", "Virtual timer expired", "Profiling timer expired",
        "Window changed", "I/O possible", "Power failure", "Bad system call"
    };
    static char buf[32];
    if (sig > 0 && sig < 32)
        return names[sig];
    if (sig >= 34 && sig <= 64)
        return numbered(buf, "Real-time signal ", sig - 34);
    return numbered(buf, "Unknown signal ", sig);
}
