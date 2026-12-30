#include "object.h"
#include "elf.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

/* A shared object is never loaded or executed by the compiler. Read its
   dynamic directory directly, without relying on optional section headers.
   Native GNU/SysV hash lookups avoid copying libc's symbol table per link. */
typedef struct {
    const unsigned char *data;
    size_t len;
    const Elf64_Phdr *ph;
    int nph;
    const Elf64_Sym *syms;
    size_t nsyms;           /* upper bound from the file-backed segment */
    size_t symend;          /* exact count, only needed for data aliases */
    const char *str;
    size_t strsz;
    const Elf64_Versym *versions;
    size_t nversions;
    const unsigned char *verdef;
    size_t defsize, ndefs;
    const uint64_t *bloom;
    uint32_t bloom_size, shift, symoffset;
    const uint32_t *buckets, *chain;
    size_t nbuckets, nchain;
} Shared;

void close_shared(Library *lib) {
    Shared *d = lib->impl;
    if (d) {
        munmap((void *)d->data, d->len);
        lib->impl = NULL;
    }
}

static _Noreturn void invalid(Library *lib, const char *what) {
    fatal("%s: invalid shared library (%s)", lib->path, what);
}

/* Bound every table by the file-backed part of its PT_LOAD. Addresses in
   PT_DYNAMIC are virtual addresses, not necessarily offsets into the file. */
static const void *table(Library *lib, size_t addr, size_t min, size_t align, size_t *avail) {
    Shared *d = lib->impl;
    for (int i = 0; i < d->nph; i++) {
        const Elf64_Phdr *p = d->ph + i;
        if (p->p_type != PT_LOAD || addr < p->p_vaddr) continue;
        size_t off = addr - p->p_vaddr;
        if (off >= p->p_filesz) continue;
        size_t remaining = p->p_filesz - off;
        if (remaining < min || ((p->p_offset + off) & (align - 1)))
            invalid(lib, "truncated or misaligned dynamic table");
        if (avail) *avail = remaining;
        return d->data + p->p_offset + off;
    }
    invalid(lib, "dynamic address outside a load segment");
}

static void hashes(Library *lib, size_t gnu, size_t sysv) {
    Shared *d = lib->impl;
    size_t available;
    if (gnu) {
        const uint32_t *h = table(lib, gnu, 16, 8, &available);
        d->nbuckets = h[0];
        d->symoffset = h[1];
        d->bloom_size = h[2];
        d->shift = h[3];
        size_t header = 4 + 2 * (size_t)d->bloom_size + d->nbuckets;
        if (!d->nbuckets || !d->bloom_size || d->shift >= 32 ||
            header > available / 4 || d->symoffset > d->nsyms)
            invalid(lib, "GNU hash table");
        d->bloom = (const uint64_t *)(h + 4);
        d->buckets = h + header - d->nbuckets;
        d->chain = h + header;
        d->nchain = available / 4 - header;
    } else if (sysv) {
        const uint32_t *h = table(lib, sysv, 8, 4, &available);
        d->nbuckets = h[0];
        d->nchain = h[1];
        if (!d->nbuckets || !d->nchain || d->nchain > d->nsyms ||
            2 + d->nbuckets + d->nchain > available / 4)
            invalid(lib, "SysV hash table");
        d->buckets = h + 2;
        d->chain = d->buckets + d->nbuckets;
    } else {
        invalid(lib, "missing dynamic hash table");
    }
}

static void directory(Library *lib) {
    Shared *d = lib->impl;
    const Elf64_Ehdr *e = (const Elf64_Ehdr *)d->data;
    if (d->len < sizeof(*e) || e->e_ident[EI_CLASS] != ELFCLASS64 ||
        e->e_ident[EI_DATA] != ELFDATA2LSB || e->e_ident[EI_VERSION] != EV_CURRENT ||
        e->e_machine != EM_X86_64 || e->e_type != ET_DYN)
        fatal("%s: expected an x86-64 ELF shared object", lib->path);
    if (e->e_phentsize != sizeof(Elf64_Phdr) || (e->e_phoff & 7) ||
        e->e_phoff > d->len || e->e_phnum > (d->len - e->e_phoff) / sizeof(Elf64_Phdr))
        invalid(lib, "program headers");
    d->ph = (const Elf64_Phdr *)(d->data + e->e_phoff);
    d->nph = e->e_phnum;

    const Elf64_Dyn *dyn = NULL;
    size_t n = 0;
    for (int i = 0; i < d->nph; i++) {
        const Elf64_Phdr *p = d->ph + i;
        if (p->p_offset > d->len || p->p_filesz > d->len - p->p_offset)
            invalid(lib, "segment outside file");
        if (p->p_type == PT_DYNAMIC) {
            if (p->p_offset & 7) invalid(lib, "misaligned PT_DYNAMIC");
            dyn = (const Elf64_Dyn *)(d->data + p->p_offset);
            n = p->p_filesz / sizeof(Elf64_Dyn);
        }
    }
    if (!dyn) invalid(lib, "missing PT_DYNAMIC");

    size_t sym = 0, str = 0, soname = 0, gnu = 0, sysv = 0, versions = 0, defs = 0;
    size_t i;
    for (i = 0; i < n && dyn[i].d_tag != DT_NULL; i++) {
        size_t v = dyn[i].d_un.d_val;
        switch (dyn[i].d_tag) {
        case DT_SYMTAB: sym = v; break;
        case DT_SYMENT:
            if (v != sizeof(Elf64_Sym)) invalid(lib, "DT_SYMENT");
            break;
        case DT_STRTAB: str = v; break;
        case DT_STRSZ: d->strsz = v; break;
        case DT_SONAME: soname = v; break;
        case DT_GNU_HASH: gnu = v; break;
        case DT_HASH: sysv = v; break;
        case DT_VERSYM: versions = v; break;
        case DT_VERDEF: defs = v; break;
        case DT_VERDEFNUM: d->ndefs = v; break;
        case DT_FLAGS_1:
            if (v & DF_1_PIE)
                fatal("%s: cannot link an executable as a shared library", lib->path);
            break;
        }
    }
    if (i == n || !sym || !str || !d->strsz)
        invalid(lib, "incomplete PT_DYNAMIC");
    size_t available;
    d->syms = table(lib, sym, sizeof(Elf64_Sym), 8, &available);
    d->nsyms = available / sizeof(Elf64_Sym);
    d->str = table(lib, str, d->strsz, 1, NULL);
    if (soname >= d->strsz || d->str[0] || d->str[d->strsz - 1])
        invalid(lib, "dynamic string table");
    if (versions) {
        d->versions = table(lib, versions, 2, 2, &available);
        d->nversions = available / 2;
    }
    if (defs || d->ndefs) {
        if (!defs || !d->ndefs || d->ndefs > 0x7fff)
            invalid(lib, "version definition count");
        d->verdef = table(lib, defs, sizeof(Elf64_Verdef), 4, &d->defsize);
    }
    hashes(lib, gnu, sysv);
    /* GNU ld uses a single empty bucket and a placeholder symoffset of
       one for a DSO with imports but no exports (e.g. a constructor-only
       plugin). In that layout .dynstr immediately follows .dynsym. */
    if (d->bloom && d->symoffset == 1 && d->nbuckets == 1 && !d->buckets[0] &&
        str > sym && (str - sym) % sizeof(Elf64_Sym) == 0) {
        size_t count = (str - sym) / sizeof(Elf64_Sym);
        if (count <= d->nsyms && count <= UINT32_MAX) d->symoffset = count;
    }
    const char *name = soname ? d->str + soname : lib->path;
    lib->name = copystr(name, strlen(name));
}

/* The glibc development symlinks libc.so and libm.so are commonly small
   ld scripts. Accept the primary DSO in GROUP or INPUT without interpreting
   arbitrary linker directives. All reads are bounded by a private NUL. */
static char *script_target(Library *lib) {
    Shared *d = lib->impl;
    if (!d->len || d->len > 65536) invalid(lib, "not ELF or a small linker script");
    char *s = copystr((const char *)d->data, d->len);
    bool list = false;
    while (*s) {
        if (s[0] == '/' && s[1] == '*') {
            char *p = strstr(s + 2, "*/");
            if (!p) invalid(lib, "unterminated script comment");
            s = p + 2;
        } else if (*s == '#') {
            while (*s && *s != '\n') s++;
        } else if ((unsigned char)*s <= ' ' || *s == '(' || *s == ')' || *s == ',') {
            s++;
        } else {
            char *p = s;
            if (*s == '"') {
                p = ++s;
                while (*s && *s != '"') s++;
                if (!*s) invalid(lib, "unterminated script string");
                *s++ = 0;
            } else {
                while ((unsigned char)*s > ' ' && *s != '(' && *s != ')' && *s != ',') s++;
                if (*s) *s++ = 0;
            }
            if (!strcmp(p, "GROUP") || !strcmp(p, "INPUT")) list = true;
            else if (list && strcmp(p, "AS_NEEDED")) {
                if (!*p || *p == '-') invalid(lib, "unsupported linker script entry");
                if (*p == '/') return p;
                const char *slash = strrchr(lib->path, '/');
                if (!slash) return p;
                return format("%.*s/%s", (int)(slash - lib->path), lib->path, p);
            }
        }
    }
    invalid(lib, "not ELF or a recognized linker script");
}

Library *read_shared(const char *path) {
    Library *lib = NEW(Library);
    for (int depth = 0; depth < 8; depth++) {
        lib->path = copystr(path, strlen(path));
        int fd = open(path, O_RDONLY);
        if (fd < 0) fatal("%s: %s", path, strerror(errno));
        off_t length = lseek(fd, 0, SEEK_END);
        if (length <= 0) invalid(lib, "empty or non-seekable file");
        Shared *d = NEW(Shared);
        lib->impl = d;
        d->len = (size_t)length;
        d->data = mmap(NULL, d->len, PROT_READ, MAP_PRIVATE, fd, 0);
        int err = errno;
        close(fd);
        if (d->data == MAP_FAILED) fatal("%s: %s", path, strerror(err));
        if (d->len >= SELFMAG && !memcmp(d->data, ELFMAG, SELFMAG)) {
            directory(lib);
            return lib;
        }
        path = script_target(lib);
        close_shared(lib);
    }
    fatal("%s: too many linker script redirects", path);
}

/* The first auxiliary record names the version, any trailing records name
   ancestors. A versioned import must pin this name in the executable:
   unversioned runtime lookup may select an older ABI of the same function. */
static char *version_name(Library *lib, uint16_t index) {
    Shared *d = lib->impl;
    const unsigned char *p = d->verdef;
    size_t left = d->defsize;
    for (size_t i = 0; i < d->ndefs; i++) {
        if (left < sizeof(Elf64_Verdef)) invalid(lib, "truncated version definition");
        const Elf64_Verdef *v = (const Elf64_Verdef *)p;
        if (v->vd_version != VER_DEF_CURRENT) invalid(lib, "unsupported version format");
        if (v->vd_ndx == index) {
            if (!v->vd_cnt || v->vd_aux < sizeof(*v) || (v->vd_aux & 3) ||
                v->vd_aux > left - sizeof(Elf64_Verdaux))
                invalid(lib, "version auxiliary record");
            const Elf64_Verdaux *a = (const Elf64_Verdaux *)(p + v->vd_aux);
            if (!a->vda_name || a->vda_name >= d->strsz)
                invalid(lib, "version name");
            const char *name = d->str + a->vda_name;
            return copystr(name, strlen(name));
        }
        if (v->vd_next < sizeof(*v) || (v->vd_next & 3) || v->vd_next > left)
            break;
        p += v->vd_next;
        left -= v->vd_next;
    }
    invalid(lib, "version index without definition");
}

static Symbol *exported(Library *lib, size_t index, const char *name) {
    Shared *d = lib->impl;
    if (index >= d->nsyms) invalid(lib, "symbol index out of range");
    const Elf64_Sym *e = d->syms + index;
    if (e->st_name >= d->strsz) invalid(lib, "symbol name out of range");
    if (!e->st_shndx || strcmp(d->str + e->st_name, name)) return NULL;
    int bind = ELF64_ST_BIND(e->st_info);
    int type = ELF64_ST_TYPE(e->st_info);
    int visibility = ELF64_ST_VISIBILITY(e->st_other);
    if (bind != STB_GLOBAL && bind != STB_WEAK && bind != STB_GNU_UNIQUE) return NULL;
    if (visibility != STV_DEFAULT && visibility != STV_PROTECTED) return NULL;
    uint16_t v = VER_NDX_GLOBAL;
    if (d->versions) {
        if (index >= d->nversions) invalid(lib, "version index out of range");
        /* Unversioned imports can only bind to the default public version. */
        v = d->versions[index];
        if (v == VER_NDX_LOCAL || (v & 0x8000)) return NULL;
    }
    /* An executable can define and export its own TLS symbol under this name.
       Whether a reference imports the library's storage is decided at link time. */
    Symbol *s = NEW(Symbol);
    s->name = copystr(name, strlen(name));
    if (v != VER_NDX_GLOBAL) s->version = version_name(lib, v);
    s->kind = type == STT_TLS ? SYM_TLS :
              type == STT_GNU_IFUNC || type == STT_FUNC ? SYM_FUNC :
              type == STT_OBJECT ? SYM_OBJECT : SYM_NOTYPE;
    s->size = e->st_size;
    s->value = e->st_value;
    s->weak = bind == STB_WEAK;
    s->visibility = visibility; /* disallow copy relocations */
    map_set(&lib->exports, s->name, s);
    return s;
}

Symbol *library_symbol(Library *lib, const char *name) {
    Symbol *cached = map_get(&lib->exports, name);
    Shared *d = lib->impl;
    if (cached || !d) return cached;
    if (d->bloom) {
        uint32_t h = 5381;
        for (const unsigned char *p = (const unsigned char *)name; *p; p++)
            h = h * 33 + *p;
        uint64_t bits = (1ULL << (h & 63)) | (1ULL << ((h >> d->shift) & 63));
        if ((d->bloom[(h / 64) % d->bloom_size] & bits) != bits) return NULL;
        size_t i = d->buckets[h % d->nbuckets];
        if (!i) return NULL;
        for (;; i++) {
            if (i < d->symoffset || i - d->symoffset >= d->nchain)
                invalid(lib, "GNU hash chain");
            uint32_t q = d->chain[i - d->symoffset];
            if ((q | 1) == (h | 1)) {
                Symbol *s = exported(lib, i, name);
                if (s) return s;
            }
            if (q & 1) break;
        }
    } else {
        uint32_t h = 0;
        for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
            h = (h << 4) + *p;
            h ^= (h & 0xf0000000U) >> 24;
            h &= 0x0fffffffU;
        }
        size_t i = d->buckets[h % d->nbuckets];
        size_t remaining = d->nchain;
        while (i) {
            if (i >= d->nchain || !remaining--) invalid(lib, "SysV hash chain");
            Symbol *s = exported(lib, i, name);
            if (s) return s;
            i = d->chain[i];
        }
    }
    return NULL;
}

/* The SysV hash explicitly records the symbol count. GNU hash buckets
   partition the exported symbols into consecutive runs, so the end of
   the last nonempty bucket is the end of the dynamic symbol table. */
static size_t symbol_count(Library *lib) {
    Shared *d = lib->impl;
    if (!d->bloom) return d->nchain;
    size_t last = 0;
    for (size_t i = 0; i < d->nbuckets; i++)
        if (d->buckets[i] > last) last = d->buckets[i];
    if (!last) return d->symoffset;
    for (;;) {
        if (last < d->symoffset || last >= d->nsyms || last - d->symoffset >= d->nchain)
            invalid(lib, "unterminated GNU hash chain");
        if (d->chain[last - d->symoffset] & 1) return last + 1;
        last++;
    }
}

/* A directly linked DSO can refer back to symbols of the executable.
   GNU hash leaves all undefined symbols in the small unhashed prefix. */
static void imports(Library *lib, Vec *out, bool for_archive) {
    Shared *d = lib->impl;
    if (!d) return;
    size_t limit = d->bloom ? d->symoffset : d->nchain;
    for (size_t i = 1; i < limit; i++) {
        const Elf64_Sym *e = d->syms + i;
        int visibility = ELF64_ST_VISIBILITY(e->st_other);
        if (e->st_shndx || !e->st_name || ELF64_ST_BIND(e->st_info) == STB_LOCAL ||
            (visibility != STV_DEFAULT && visibility != STV_PROTECTED)) continue;
        if (for_archive) {
            if (ELF64_ST_BIND(e->st_info) == STB_WEAK) continue;
            if (d->versions) {
                if (i >= d->nversions) invalid(lib, "import version out of range");
                if (d->versions[i] != VER_NDX_GLOBAL) continue;
            }
        }
        if (e->st_name >= d->strsz) invalid(lib, "import name out of range");
        const char *name = d->str + e->st_name;
        push(out, copystr(name, strlen(name)));
    }
}

void library_imports(Library *lib, Vec *out) { imports(lib, out, false); }
void library_requests(Library *lib, Vec *out) { imports(lib, out, true); }

/* A COPY relocation must redirect every public alias of a datum to the
   same storage. For example, libc updates __environ while C code may
   reference environ. Keep the common function-only path free of scans. */
void library_aliases(Library *lib, Symbol *def, Vec *out) {
    Shared *d = lib->impl;
    if (!d || def->kind != SYM_OBJECT || !def->size) return;
    if (!d->symend) d->symend = symbol_count(lib);
    for (size_t i = 1; i < d->symend; i++) {
        const Elf64_Sym *e = d->syms + i;
        if (e->st_value != def->value || e->st_size != def->size ||
            ELF64_ST_TYPE(e->st_info) != STT_OBJECT || !e->st_shndx ||
            ELF64_ST_VISIBILITY(e->st_other) != STV_DEFAULT) continue;
        if (e->st_name >= d->strsz) invalid(lib, "alias name out of range");
        const char *name = d->str + e->st_name;
        if (!strcmp(name, def->name)) continue;
        if (d->versions) {
            if (i >= d->nversions) invalid(lib, "alias version out of range");
            if (d->versions[i] & 0x8000) continue;
        }
        Symbol *s = library_symbol(lib, name);
        if (s && s->kind == SYM_OBJECT && s->value == def->value && s->size == def->size)
            push(out, s);
    }
}
