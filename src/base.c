#include "base.h"
#include "parallel.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

Options opt;

/* Each page is touched only when used. Avoid a malloc header and a memset
   per token, type and expression; large arrays get their own mapping. */
typedef struct Chunk Chunk;
struct Chunk {
    Chunk *prev;
    size_t len;
};
typedef struct {
    Chunk *chunks;
    unsigned char *cursor;
    size_t available, used;
} Arena;

static Arena session, unit, results;
static Arena *current = &session;
static size_t peak;

/* Retain one fixed-size mapping across translation units. Only the dirty
   prefix needs clearing; overflow mappings still have per-file lifetime. */
enum { PAGE_BLOCK = 2 * 1024 * 1024, UNIT_CACHE = 4 * 1024 * 1024 };
static Chunk *recycled;
static size_t dirty;

static void grow_arena(Arena *a, size_t n) {
    /* Never publish a pointer into a child-private extension mapping.
       Only a fully copied result is installed in the parent's queue. */
    if (a == &results) _exit(WORKER_FULL);
    size_t min = n + sizeof(Chunk);
    bool batch_head = a == &unit && !a->chunks && min <= UNIT_CACHE;
    bool big = min >= 512 * 1024 || a->used > 1024 * 1024;
    Chunk *c = batch_head ? recycled : NULL;
    if (c) {
        recycled = NULL;
        memset(c + 1, 0, dirty);
    } else {
        size_t len = batch_head ? UNIT_CACHE :
                     big ? align_up(min, PAGE_BLOCK) : 1024 * 1024;
        c = mmap(NULL, len, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (c == MAP_FAILED)
            fatal("out of memory allocating %zu bytes", n);
        /* Hint before even the header store. Small files should fault in
           just a few 4 KiB pages. Ordinary pages work equally well. */
        if (big) madvise(c, len, MADV_HUGEPAGE);
        c->len = len;
    }
    c->prev = a->chunks;
    a->chunks = c;
    a->available = c->len - sizeof(Chunk);
    a->cursor = (unsigned char *)(c + 1);
}

void *alloc(size_t size) {
    if (size > SIZE_MAX / 2)
        fatal("allocation size overflow");
    size_t n = (size + 15) & ~(size_t)15;
    if (!n)
        n = 16;
    Arena *a = current;
    a->used += n;
    if (n > a->available)
        grow_arena(a, n);
    void *p = a->cursor;
    a->cursor += n;
    a->available -= n;
    return p;
}

size_t arena_bytes(void) {
    size_t live = session.used + unit.used;
    return peak > live ? peak : live;
}

void result_arena(void *base, size_t size) {
    if (base) {
        results.cursor = base;
        results.available = size;
    }
    current = &results;
}

void unit_arena(bool selected) {
    current = selected ? &unit : &session;
}

static void release(Arena *a) {
    while (a->chunks) {
        Chunk *c = a->chunks;
        a->chunks = c->prev;
        if (a == &unit && !a->chunks && c->len == UNIT_CACHE) {
            recycled = c;
            dirty = a->used < UNIT_CACHE - sizeof(Chunk) ? a->used : UNIT_CACHE - sizeof(Chunk);
        } else {
            munmap(c, c->len);
        }
    }
    a->cursor = NULL;
    a->available = a->used = 0;
}

void release_unit(void) {
    peak = arena_bytes();
    current = &session;
    release(&unit);
}

void arena_reset(void) {
    release_unit();
    release(&session);
    if (recycled) {
        munmap(recycled, recycled->len);
        recycled = NULL;
    }
    peak = 0;
}

size_t align_up(size_t n, size_t align) {
    if (!align || (align & (align - 1)) || n > SIZE_MAX - (align - 1))
        fatal("invalid or overflowing alignment");
    return (n + align - 1) & ~(align - 1);
}

char *copystr(const char *p, size_t len) {
    if (len == SIZE_MAX)
        fatal("string too long");
    char *s = alloc(len + 1);
    if (len)
        memcpy(s, p, len);
    return s;
}

static size_t capacity(Buf *b, size_t extra) {
    if (extra > SIZE_MAX / 2 - b->len)
        fatal("buffer too large");
    size_t cap = b->cap ? b->cap : 64;
    while (cap < b->len + extra)
        cap *= 2;
    return cap;
}

void reserve(Buf *b, size_t extra) {
    if (extra <= b->cap - b->len)
        return;
    size_t cap = capacity(b, extra);
    unsigned char *s = alloc(cap);
    if (b->len)
        memcpy(s, b->data, b->len);
    b->data = s;
    b->cap = cap;
}

/* A large token stream can grow many times as headers are included.
   Give it its own arena mapping and move pages instead of copying all
   previous tokens. No pointers into the stream survive a growth. */
void reserve_stream(Buf *b, size_t extra) {
    if (extra <= b->cap - b->len)
        return;
    size_t cap = capacity(b, extra);
    Arena *a = current;
    if (cap < PAGE_BLOCK || a == &results) {
        reserve(b, extra);
        return;
    }
    size_t bytes = cap + sizeof(Chunk);
    if (b->cap >= PAGE_BLOCK) {
        Chunk **link = &a->chunks;
        while (*link && (void *)(*link + 1) != b->data)
            link = &(*link)->prev;
        if (*link && (*link)->len == b->cap + sizeof(Chunk)) {
            Chunk *c = mremap(*link, (*link)->len, bytes, MREMAP_MAYMOVE);
            if (c != MAP_FAILED) {
                *link = c;
                c->len = bytes;
                a->used += cap - b->cap;
                b->data = (unsigned char *)(c + 1);
                b->cap = cap;
                return;
            }
        }
    }
    Chunk *c = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (c == MAP_FAILED)
        fatal("out of memory allocating %zu bytes", cap);
    madvise(c, bytes, MADV_HUGEPAGE);
    c->prev = a->chunks;
    c->len = bytes;
    a->chunks = c;
    a->used += cap;
    if (b->len)
        memcpy(c + 1, b->data, b->len);
    b->data = (unsigned char *)(c + 1);
    b->cap = cap;
}

void append(Buf *b, const void *p, size_t n) {
    if (!n)
        return;
    reserve(b, n);
    memcpy(b->data + b->len, p, n);
    b->len += n;
}

void byte(Buf *b, unsigned value) {
    if (b->cap == b->len)
        reserve(b, 1);
    b->data[b->len++] = (unsigned char)value;
}

void zeros(Buf *b, size_t n) {
    if (n) {
        reserve(b, n);
        memset(b->data + b->len, 0, n);
        b->len += n;
    }
}

void pad(Buf *b, size_t align) {
    zeros(b, align_up(b->len, align) - b->len);
}

char *cstr(Buf *b) {
    reserve(b, 1);
    b->data[b->len] = 0;
    return (char *)b->data;
}

static void vprints(Buf *b, const char *fmt, va_list args) {
    va_list dup;
    va_copy(dup, args);
    reserve(b, 32);
    int n = vsnprintf((char *)b->data + b->len, b->cap - b->len, fmt, dup);
    va_end(dup);
    if (n < 0)
        fatal("invalid format string");
    if ((size_t)n >= b->cap - b->len) {
        reserve(b, (size_t)n + 1);
        vsnprintf((char *)b->data + b->len, b->cap - b->len, fmt, args);
    }
    b->len += n;
}

void prints(Buf *b, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vprints(b, fmt, args);
    va_end(args);
}

char *format(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    Buf b = {0};
    vprints(&b, fmt, args);
    va_end(args);
    return cstr(&b);
}

char *quote_filename(const char *s) {
    Buf b = {0};
    byte(&b, '"');
    for (; *s; s++) {
        unsigned c = (unsigned char)*s;
        if (c < 32 || c == 127) {
            prints(&b, "\\%03o", c);
        } else {
            if (c == '"' || c == '\\')
                byte(&b, '\\');
            byte(&b, c);
        }
    }
    byte(&b, '"');
    return cstr(&b);
}

void push(Vec *v, void *item) {
    if (v->len == v->cap) {
        if (v->cap > INT_MAX / 2)
            fatal("too many items");
        v->cap = v->cap ? v->cap * 2 : 8;
        void **data = ARRAY(void *, v->cap);
        if (v->len)
            memcpy(data, v->data, sizeof(void *) * v->len);
        v->data = data;
    }
    v->data[v->len++] = item;
}

struct Entry {
    const char *key;
    size_t len;
    uint32_t hash;
    void *value;
};

uint32_t hash_bytes(const char *s, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++)
        h = (h ^ (unsigned char)s[i]) * 16777619u;
    return h ^ (h >> 16);
}

static Entry *probe(Map *m, const char *s, size_t len, uint32_t hash) {
    size_t mask = m->cap - 1;
    for (size_t i = hash & mask;; i = (i + 1) & mask) {
        Entry *e = &m->slots[i];
        if (!e->key || (e->hash == hash && e->len == len &&
                        (e->key == s || !memcmp(e->key, s, len))))
            return e;
    }
}

void *map_getn(Map *m, const char *s, size_t len) {
    if (!m->len)
        return NULL;
    return probe(m, s, len, hash_bytes(s, len))->value;
}

void map_reserve(Map *m, size_t count) {
    if (!count || count < m->cap - m->cap / 4)
        return;
    if (count > SIZE_MAX / 4 / sizeof(Entry))
        fatal("too many map entries");
    size_t cap = m->cap ? m->cap : 8;
    while (count >= cap - cap / 4)
        cap *= 2;
    Entry *slots = ARRAY(Entry, cap);
    size_t mask = cap - 1;
    for (size_t i = 0; i < m->cap; i++) {
        Entry *e = &m->slots[i];
        if (!e->key)
            continue;
        /* Old keys are distinct. We only need an empty slot. */
        size_t j = e->hash & mask;
        while (slots[j].key)
            j = (j + 1) & mask;
        slots[j] = *e;
    }
    m->slots = slots;
    m->cap = cap;
}

void **map_slot(Map *m, const char *s, size_t len) {
    if ((m->len + 1) * 4 >= m->cap * 3)
        map_reserve(m, m->len + 1);
    uint32_t h = hash_bytes(s, len);
    Entry *e = probe(m, s, len, h);
    if (!e->key) {
        e->key = s;
        e->hash = h;
        e->len = len;
        m->len++;
    }
    return &e->value;
}

void *map_setn(Map *m, const char *s, size_t len, void *value) {
    void **slot = map_slot(m, s, len);
    void *prev = *slot;
    *slot = value;
    return prev;
}

void *map_get(Map *m, const char *key) {
    return map_getn(m, key, strlen(key));
}

void *map_set(Map *m, const char *key, void *value) {
    return map_setn(m, key, strlen(key), value);
}

bool equal(Token *t, const char *s) {
    /* Keyword tests overwhelmingly disagree at the first byte. */
    for (int i = 0; i < t->len; i++) {
        if (!s[i] || s[i] != t->text[i])
            return false;
    }
    return !s[t->len];
}

char *spelling(Token *t) {
    return t->kind == TK_EOF ? "<end of input>" : copystr(t->text, t->len);
}

/* tools/pack.c writes a sorted index of triples (name, data, size) with
   relative offsets. No file opens or pointer relocations for the index. */
static const unsigned char *resource(const char *path, size_t *len) {
#ifdef HAYA_BUNDLED
    extern const uint32_t haya_bundle[];
    if (path[0] != '@' || strncmp(path, "@haya/", 6))
        return NULL;
    const unsigned char *bytes = (const unsigned char *)haya_bundle;
    uint32_t lo = 0, hi = haya_bundle[0];
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        const uint32_t *entry = haya_bundle + 1 + 3 * mid;
        int order = strcmp(path + 6, (const char *)bytes + entry[0]);
        if (!order) {
            if (len)
                *len = entry[2];
            return bytes + entry[1];
        }
        if (order < 0)
            hi = mid;
        else
            lo = mid + 1;
    }
#else
    (void)path;
    (void)len;
#endif
    return NULL;
}

bool bundled(const char *path, size_t *len) {
    return resource(path, len) != NULL;
}

unsigned char *read_file(const char *path, size_t *size) {
    const unsigned char *bytes = resource(path, size);
    if (bytes) {
        unsigned char *copy = alloc(*size + 8);
        memcpy(copy, bytes, *size);
        return copy;
    }
    bool std = !strcmp(path, "-");
    int fd = std ? 0 : open(path, O_RDONLY);
    if (fd < 0)
        return NULL;
    Buf b = {0};
    struct stat st;
    if (!fstat(fd, &st) && st.st_size > 0 && S_ISREG(st.st_mode)) {
        if ((uint64_t)st.st_size > INT32_MAX)
            fatal("%s: file too large", path);
        b.cap = (size_t)st.st_size + 8;
        b.data = alloc(b.cap);
    }
    for (;;) {
        if (b.len == b.cap)
            reserve(&b, 8192);
        ssize_t n = read(fd, b.data + b.len, b.cap - b.len);
        if (!n)
            break;
        if (n < 0) {
            if (errno == EINTR)
                continue;
            int err = errno;
            if (!std)
                close(fd);
            errno = err;
            return NULL;
        }
        b.len += (size_t)n;
    }
    if (!std)
        close(fd);
    *size = b.len;
    zeros(&b, 8);
    return b.data;
}

void write_file(const char *path, const void *p, size_t size, bool executable) {
    bool std = !strcmp(path, "-");
    int fd = std ? 1 : open(path, O_CREAT | O_WRONLY | O_TRUNC, executable ? 0777 : 0666);
    if (fd < 0)
        fatal("%s: %s", path, strerror(errno));
    const unsigned char *data = p;
    while (size) {
        ssize_t n = write(fd, data, size);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            fatal("%s: write failed: %s", path, strerror(errno));
        size -= n;
        data += n;
    }
    if (!std) {
        if (executable) {
            struct stat st;
            if (!fstat(fd, &st) && S_ISREG(st.st_mode) && !(st.st_mode & S_IXUSR))
                if (fchmod(fd, (st.st_mode & 0777) | S_IXUSR) < 0)
                    fatal("%s: chmod failed: %s", path, strerror(errno));
        }
        if (close(fd))
            fatal("%s: close failed: %s", path, strerror(errno));
    }
}

_Noreturn void fatal(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    if (opt.messages && opt.messages->len)
        fwrite(opt.messages->data, 1, opt.messages->len, stderr);
    fputs("haya: error: ", stderr);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fputc('\n', stderr);
    exit(1);
}

static void diagnostic(Token *t, const char *level, const char *fmt, va_list args) {
    Source *s = t ? t->file : NULL;
    const char *start = NULL;
    if (s && s->text && (uintptr_t)t->text >= (uintptr_t)s->text &&
        (uintptr_t)t->text <= (uintptr_t)s->text + s->len) {
        start = t->text;
        while (start > s->text && start[-1] != '\n')
            start--;
    }
    /* Assemble a complete diagnostic before writing it. Parallel workers
       retain nonfatal warnings so the parent can report in input order. */
    Buf immediate = {0};
    Buf *b = opt.messages ? opt.messages : &immediate;
    if (s) {
        prints(b, "%s:%d:", s->path, t->line);
        if (start)
            prints(b, "%td:", t->text - start + 1);
        byte(b, ' ');
    } else {
        append(b, "haya: ", 6);
    }
    prints(b, "%s: ", level);
    vprints(b, fmt, args);
    byte(b, '\n');
    if (start) {
        if (t->text - start > 130) {
            start = t->text - 120;
            append(b, "... ", 4);
        } else {
            append(b, "    ", 4);
        }
        const char *end = t->text;
        while (*end && *end != '\n' && end - start < 180)
            end++;
        append(b, start, end - start);
        append(b, "\n    ", 5);
        for (const char *p = start; p < t->text; p++)
            byte(b, *p == '\t' ? '\t' : ' ');
        byte(b, '^');
        for (int i = 1; i < t->len && i < end - t->text; i++)
            byte(b, '~');
        byte(b, '\n');
    }
    if (!opt.messages || !strcmp(level, "error"))
        fwrite(b->data, 1, b->len, stderr);
}

_Noreturn void error_tok(Token *t, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    diagnostic(t, "error", fmt, args);
    va_end(args);
    exit(1);
}

void warn_tok(Token *t, const char *fmt, ...) {
    if (opt.quiet)
        return;
    va_list args;
    va_start(args, fmt);
    diagnostic(t, opt.werror ? "error" : "warning", fmt, args);
    va_end(args);
    if (opt.werror)
        exit(1);
}
