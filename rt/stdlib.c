/* Single-threaded startup and utility library for Haya's static Linux target. */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <malloc.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

/* Each size class lists slabs with space. A full slab is reinserted when a
   block is freed. Untouched blocks occupy no physical pages until requested.
   Direct mappings store a negative mapping size and the original mmap base
   so over-aligned allocations can be freed through the same interface. */
enum { SLAB_BYTES = 65536, CLASSES = 9, MIN_SIZE = 16 };
typedef struct Block Block;
typedef struct Slab Slab;
struct Block {
    union { Slab *slab; Block *next; void *base; };
    ptrdiff_t capacity;
};
_Static_assert(sizeof(Block) == MIN_SIZE, "block header must preserve allocation alignment");
struct Slab {
    Slab *prev, *next;
    Block *recycled;
    unsigned char *unused;
    size_t available;
    int bucket, live;
};
static Slab *slabs[CLASSES];

static void link_slab(Slab *s) {
    s->prev = NULL;
    s->next = slabs[s->bucket];
    if (s->next)
        s->next->prev = s;
    slabs[s->bucket] = s;
}

static void unlink_slab(Slab *s) {
    if (s->prev)
        s->prev->next = s->next;
    else
        slabs[s->bucket] = s->next;
    if (s->next)
        s->next->prev = s->prev;
}

static void *map_memory(size_t n) {
    void *base = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return base == MAP_FAILED ? NULL : base;
}

static void *map_aligned(size_t alignment, size_t n) {
    if (!n)
        n = 1;
    if (alignment > PTRDIFF_MAX || n > (size_t)PTRDIFF_MAX - alignment) {
        errno = ENOMEM;
        return NULL;
    }
    /* The mapping is page-aligned and alignment is a power of two >= 16.
       The first strictly higher aligned address leaves room for the header. */
    size_t length = n + alignment;
    void *base = map_memory(length);
    if (!base)
        return NULL;
    uintptr_t address = (uintptr_t)base + alignment;
    Block *end = (Block *)(address & ~(alignment - 1));
    Block *h = end - 1;
    h->base = base;
    h->capacity = -(ptrdiff_t)length;
    return end;
}

void *malloc(size_t n) {
    if (n > (MIN_SIZE << (CLASSES - 1)))
        return map_aligned(MIN_SIZE, n);
    int bucket = 0;
    size_t capacity = MIN_SIZE;
    while (capacity < n) {
        bucket++;
        capacity *= 2;
    }

    size_t stride = capacity + sizeof(Block);
    Slab *s = slabs[bucket];
    if (!s) {
        s = map_memory(SLAB_BYTES);
        if (!s)
            return NULL;
        s->bucket = bucket;
        size_t header = (sizeof(Slab) + 15) & ~(size_t)15;
        s->unused = (unsigned char *)s + header;
        s->available = (SLAB_BYTES - header) / stride;
        link_slab(s);
    }
    Block *h = s->recycled;
    if (h) {
        s->recycled = h->next;
    } else {
        h = (Block *)s->unused;
        s->unused += stride;
    }
    s->live++;
    if (!--s->available)
        unlink_slab(s);
    h->slab = s;
    h->capacity = (ptrdiff_t)capacity;
    return h + 1;
}

void free(void *ptr) {
    if (!ptr)
        return;
    Block *h = (Block *)ptr - 1;
    if (h->capacity < 0) {
        munmap(h->base, (size_t)-h->capacity);
        return;
    }
    Slab *s = h->slab;
    h->next = s->recycled;
    s->recycled = h;
    if (!s->available++)
        link_slab(s);
    /* Retain at most one idle slab per class for short allocation bursts. */
    if (!--s->live && (s->prev || s->next)) {
        unlink_slab(s);
        munmap(s, SLAB_BYTES);
    }
}

int malloc_trim(size_t pad) {
    (void)pad;
    int released = 0;
    for (int i = 0; i < CLASSES; i++) {
        Slab *s = slabs[i];
        while (s && s->live)
            s = s->next;
        if (s) {
            unlink_slab(s);
            munmap(s, SLAB_BYTES);
            released = 1;
        }
    }
    return released;
}

size_t malloc_usable_size(void *ptr) {
    if (!ptr)
        return 0;
    Block *h = (Block *)ptr - 1;
    if (h->capacity < 0)
        return (size_t)-h->capacity - ((uintptr_t)ptr - (uintptr_t)h->base);
    return (size_t)h->capacity;
}

void *realloc(void *ptr, size_t n) {
    if (!ptr)
        return malloc(n);
    if (!n) {
        free(ptr);
        return NULL;
    }
    size_t old = malloc_usable_size(ptr);
    if (n <= old && (old <= SLAB_BYTES || n >= old / 4))
        return ptr;
    void *p = malloc(n);
    if (p) {
        memcpy(p, ptr, n < old ? n : old);
        free(ptr);
    }
    return p;
}

void *reallocarray(void *ptr, size_t count, size_t size) {
    if (size && count > SIZE_MAX / size) {
        errno = ENOMEM;
        return NULL;
    }
    return realloc(ptr, count * size);
}

void *calloc(size_t count, size_t size) {
    void *p = reallocarray(NULL, count, size);
    if (p && ((Block *)p)[-1].capacity > 0)
        memset(p, 0, count * size);
    return p;
}

void *memalign(size_t alignment, size_t n) {
    if (!alignment || (alignment & (alignment - 1))) {
        errno = EINVAL;
        return NULL;
    }
    return alignment <= MIN_SIZE ? malloc(n) : map_aligned(alignment, n);
}

int posix_memalign(void **dest, size_t alignment, size_t n) {
    if (alignment < sizeof(void *))
        return EINVAL;
    int saved = errno;
    void *p = memalign(alignment, n);
    int result = p ? 0 : errno;
    errno = saved;
    if (p)
        *dest = p;
    return result;
}

void *aligned_alloc(size_t alignment, size_t n) {
    if (!alignment || n % alignment) {
        errno = EINVAL;
        return NULL;
    }
    return memalign(alignment, n);
}

void *valloc(size_t n) { return memalign(4096, n); }

void *pvalloc(size_t n) {
    if (n > SIZE_MAX - 4095) {
        errno = ENOMEM;
        return NULL;
    }
    return valloc(n ? (n + 4095) & ~(size_t)4095 : 4096);
}

/* Initialization and termination. Register finalizers first, so that
   callbacks registered by constructors also run before finalization. */
typedef void (*Hook)(void);
extern Hook __init_array_start[], __init_array_end[];
extern Hook __fini_array_start[], __fini_array_end[];
extern int main(int, char **, char **);

static Hook normal_hooks[128], quick_hooks[128];
static size_t normal_count, quick_count;
char **environ;

int atexit(Hook fn) {
    if (normal_count == sizeof(normal_hooks) / sizeof(Hook))
        return -1;
    normal_hooks[normal_count++] = fn;
    return 0;
}

int at_quick_exit(Hook fn) {
    if (quick_count == sizeof(quick_hooks) / sizeof(Hook))
        return -1;
    quick_hooks[quick_count++] = fn;
    return 0;
}

_Noreturn void exit(int status) {
    while (normal_count)
        normal_hooks[--normal_count]();
    fflush(NULL);
    _exit(status);
}

_Noreturn void quick_exit(int status) {
    while (quick_count)
        quick_hooks[--quick_count]();
    _exit(status);
}

_Noreturn void abort(void) {
    raise(SIGABRT);
    _exit(128 + SIGABRT);
}

_Noreturn void __assert_fail(const char *expr, const char *file, unsigned line, const char *fn) {
    fprintf(stderr, "%s:%u: %s: assertion failed: %s\n", file, line, fn, expr);
    abort();
}

static void finalize(void) {
    Hook *end = __fini_array_end;
    while (end != __fini_array_start)
        (*--end)();
}

_Noreturn void __haya_start(int argc, char **argv, char **envp) {
    environ = envp;
    atexit(finalize);
    for (Hook *p = __init_array_start; p != __init_array_end; p++)
        (*p)();
    exit(main(argc, argv, envp));
}

static char **find_entry(const char *name, size_t n) {
    if (environ)
        for (char **p = environ; *p; p++)
            if (!strncmp(*p, name, n) && (*p)[n] == '=')
                return p;
    return NULL;
}

char *getenv(const char *name) {
    if (!*name || strchr(name, '='))
        return NULL;
    size_t n = strlen(name);
    char **p = find_entry(name, n);
    return p ? *p + n + 1 : NULL;
}

/* The initial vector lives on the process stack. Only grow vectors owned
   here, and keep previously returned environment strings valid. */
static char **owned_env;
static int insert_entry(char *entry, size_t len) {
    char **found = find_entry(entry, len);
    if (found) {
        *found = entry;
        return 0;
    }
    size_t n = 0;
    while (environ && environ[n])
        n++;
    bool owned = environ == owned_env;
    char **v = reallocarray(owned ? owned_env : NULL, n + 2, sizeof(char *));
    if (!v)
        return -1;
    if (!owned && n)
        memcpy(v, environ, n * sizeof(char *));
    v[n] = entry;
    v[n + 1] = NULL;
    owned_env = environ = v;
    return 0;
}

int setenv(const char *name, const char *value, int overwrite) {
    if (!*name || strchr(name, '=')) {
        errno = EINVAL;
        return -1;
    }
    size_t n = strlen(name);
    if (!overwrite && find_entry(name, n))
        return 0;
    size_t m = strlen(value);
    char *entry = malloc(n + m + 2);
    if (!entry)
        return -1;
    memcpy(entry, name, n);
    entry[n] = '=';
    memcpy(entry + n + 1, value, m + 1);
    if (!insert_entry(entry, n))
        return 0;
    free(entry);
    return -1;
}

int unsetenv(const char *name) {
    if (!*name || strchr(name, '=')) {
        errno = EINVAL;
        return -1;
    }
    size_t n = strlen(name);
    if (environ) {
        char **dst = environ;
        for (char **p = environ; *p; p++)
            if (strncmp(*p, name, n) || (*p)[n] != '=')
                *dst++ = *p;
        *dst = NULL;
    }
    return 0;
}

int putenv(char *entry) {
    char *eq = strchr(entry, '=');
    if (eq == entry) {
        errno = EINVAL;
        return -1;
    }
    return eq ? insert_entry(entry, (size_t)(eq - entry)) : unsetenv(entry);
}

int clearenv(void) {
    free(owned_env);
    environ = owned_env = NULL;
    return 0;
}

/* LP64 long, long long and intmax_t have identical numeric ranges. Continue
   to consume digits on overflow so the end pointer always follows the input. */
static unsigned digit(unsigned char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z')
        return c - 'A' + 10;
    return 36;
}

static unsigned long parse_integer(const char *s, char **end, int base, bool uns) {
    if (base != 0 && (base < 2 || base > 36)) {
        errno = EINVAL;
        return 0;
    }
    const char *p = s;
    while (isspace((unsigned char)*p))
        p++;
    bool negative = *p == '-';
    if (negative || *p == '+')
        p++;
    if ((!base || base == 16) && *p == '0' && (p[1] == 'x' || p[1] == 'X')
        && digit((unsigned char)p[2]) < 16) {
        p += 2;
        base = 16;
    } else if (!base) {
        base = *p == '0' ? 8 : 10;
    }

    unsigned long limit = uns ? ULONG_MAX : (unsigned long)LONG_MAX + negative;
    unsigned long radix = (unsigned long)base;
    unsigned long max_prefix = limit / radix, max_digit = limit % radix;
    unsigned long value = 0;
    const char *start = p;
    bool overflow = false;
    unsigned d;
    while ((d = digit((unsigned char)*p)) < radix) {
        if (value > max_prefix || (value == max_prefix && d > max_digit))
            overflow = true;
        value = value * radix + d;
        p++;
    }
    if (end)
        *end = (char *)(p == start ? s : p);
    if (overflow) {
        errno = ERANGE;
        return uns || !negative ? limit : 0UL - limit;
    }
    return negative ? 0UL - value : value;
}

long strtol(const char *s, char **end, int base) {
    return (long)parse_integer(s, end, base, false);
}
unsigned long strtoul(const char *s, char **end, int base) {
    return parse_integer(s, end, base, true);
}
long long strtoll(const char *s, char **end, int base) { return strtol(s, end, base); }
unsigned long long strtoull(const char *s, char **end, int base) { return strtoul(s, end, base); }
intmax_t strtoimax(const char *s, char **end, int base) { return strtol(s, end, base); }
uintmax_t strtoumax(const char *s, char **end, int base) { return strtoul(s, end, base); }
int atoi(const char *s) { return (int)strtol(s, NULL, 10); }
long atol(const char *s) { return strtol(s, NULL, 10); }
long long atoll(const char *s) { return strtol(s, NULL, 10); }

int abs(int n) { return n < 0 ? -n : n; }
long labs(long n) { return n < 0 ? -n : n; }
long long llabs(long long n) { return n < 0 ? -n : n; }
intmax_t imaxabs(intmax_t n) { return labs(n); }
div_t div(int a, int b) { div_t d = {a / b, a % b}; return d; }
ldiv_t ldiv(long a, long b) { ldiv_t d = {a / b, a % b}; return d; }
lldiv_t lldiv(long long a, long long b) { lldiv_t d = {a / b, a % b}; return d; }
imaxdiv_t imaxdiv(intmax_t a, intmax_t b) { imaxdiv_t d = {a / b, a % b}; return d; }

static unsigned rand_state = 1;
void srand(unsigned seed) { rand_state = seed; }
int rand_r(unsigned *state) {
    *state = *state * 1664525U + 1013904223U;
    unsigned x = *state;
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    return (int)(x >> 1);
}
int rand(void) { return rand_r(&rand_state); }
void srandom(unsigned seed) { srand(seed); }
long random(void) { return rand(); }

/* In-place heap sort avoids allocation failures and recursion on adversarial
   input. Comparators always receive pointers into the original array. */
typedef int (*Compare)(const void *, const void *);
typedef int (*CompareR)(const void *, const void *, void *);
typedef struct {
    char *base;
    size_t width;
    Compare cmp;
    CompareR cmp_r;
    void *ctx;
} Sort;

void *bsearch(const void *key, const void *base, size_t n, size_t width, Compare cmp) {
    size_t first = 0;
    while (first < n) {
        size_t mid = first + (n - first) / 2;
        const char *p = (const char *)base + mid * width;
        int order = cmp(key, p);
        if (!order)
            return (void *)p;
        if (order < 0)
            n = mid;
        else
            first = mid + 1;
    }
    return NULL;
}

static bool less(Sort *s, size_t a, size_t b) {
    char *x = s->base + a * s->width, *y = s->base + b * s->width;
    return (s->cmp ? s->cmp(x, y) : s->cmp_r(x, y, s->ctx)) < 0;
}

static void exchange(Sort *s, size_t a, size_t b) {
    char *x = s->base + a * s->width, *y = s->base + b * s->width;
    for (size_t i = 0; i < s->width; i++) {
        char c = x[i];
        x[i] = y[i];
        y[i] = c;
    }
}

static void sift(Sort *s, size_t i, size_t n) {
    while (i < n / 2) {
        size_t child = 2 * i + 1;
        if (child + 1 < n && less(s, child, child + 1))
            child++;
        if (!less(s, i, child))
            break;
        exchange(s, i, child);
        i = child;
    }
}

static void sort(Sort *s, size_t n) {
    for (size_t i = n / 2; i; i--)
        sift(s, i - 1, n);
    while (n > 1) {
        exchange(s, 0, --n);
        sift(s, 0, n);
    }
}

void qsort(void *p, size_t n, size_t width, Compare cmp) {
    Sort s = {p, width, cmp, NULL, NULL};
    sort(&s, n);
}

void qsort_r(void *p, size_t n, size_t width, CompareR cmp, void *ctx) {
    Sort s = {p, width, NULL, cmp, ctx};
    sort(&s, n);
}

/* Create the file atomically. Do not expose an unchecked temporary name. */
static int make_temp(char *path, int suffix, int flags, bool directory) {
    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    size_t len = strlen(path);
    if (suffix < 0 || len < (size_t)suffix + 6 || memcmp(path + len - suffix - 6, "XXXXXX", 6)) {
        errno = EINVAL;
        return -1;
    }
    char *slot = path + len - suffix - 6;
    for (int attempt = 0; attempt < 128; attempt++) {
        unsigned char bytes[6];
        size_t got = 0;
        while (got < sizeof(bytes)) {
            ssize_t n = getrandom(bytes + got, sizeof(bytes) - got, 0);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                return -1;
            got += (size_t)n;
        }
        for (int i = 0; i < 6; i++)
            slot[i] = alphabet[bytes[i] % (sizeof(alphabet) - 1)];
        int rc = directory ? mkdir(path, 0700)
                           : open(path, (flags & ~O_ACCMODE) | O_CREAT | O_EXCL | O_RDWR, 0600);
        if (rc >= 0 || errno != EEXIST)
            return rc;
    }
    return -1;
}

int mkostemps(char *path, int suffix, int flags) { return make_temp(path, suffix, flags, false); }
int mkstemps(char *path, int suffix) { return mkostemps(path, suffix, 0); }
int mkostemp(char *path, int flags) { return mkostemps(path, 0, flags); }
int mkstemp(char *path) { return mkostemps(path, 0, 0); }
char *mkdtemp(char *path) { return make_temp(path, 0, 0, true) == 0 ? path : NULL; }
