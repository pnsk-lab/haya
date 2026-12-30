#include "object.h"

/* Symbols from different inputs share an output symbol unless they have
   internal linkage. Keeping that identity stable lets later definitions
   override a tentative or weak definition without walking old relocations. */
enum { WEAK_REF, STRONG_REF, WEAK_DEF, TENTATIVE_DEF, STRONG_DEF };

static int strength(Symbol *s) {
    if (s->sec == SEC_UNDEF) return s->weak ? WEAK_REF : STRONG_REF;
    if (s->weak) return WEAK_DEF;
    if (s->sec == SEC_COMMON) return TENTATIVE_DEF;
    return STRONG_DEF;
}

static void merge_symbol(Object *out, Object *in, Symbol *s, size_t *base) {
    Symbol *t = symbol(out, s->name, s->local);
    s->resolved = t;
    t->referenced |= s->referenced;
    /* ELF requires the most restrictive visibility across all inputs.
       The non-default STV_* values run from most to least restrictive. */
    if (!t->visibility || (s->visibility && s->visibility < t->visibility))
        t->visibility = s->visibility;

    /* aux records the origin only during the merge, for diagnostics. */
    if (t->aux) {
        if (s->kind && t->kind && ((s->kind == SYM_TLS) != (t->kind == SYM_TLS)))
            fatal("inconsistent thread-local declarations for '%s' in %s and %s",
                  s->name, (char *)t->aux, in->path);
        if (strength(t) == STRONG_DEF && strength(s) == STRONG_DEF)
            fatal("multiple definition of '%s' in %s and %s",
                  s->name, (char *)t->aux, in->path);
        if (t->sec == SEC_COMMON && s->sec == SEC_COMMON) {
            if (s->size > t->size) t->size = s->size;
            if (s->value > t->value) t->value = s->value;
            t->weak &= s->weak;
            return;
        }
        if (strength(t) >= strength(s)) {
            if (t->kind == SYM_NOTYPE) t->kind = s->kind;
            return;
        }
    }
    t->aux = in->path;
    t->sec = s->sec;
    t->weak = s->weak;
    if (s->kind != SYM_NOTYPE) t->kind = s->kind;
    t->size = s->size;
    t->value = s->value;
    if (s->sec > SEC_UNDEF && s->sec < SEC_COUNT) {
        if (t->value > SIZE_MAX - base[s->sec])
            fatal("%s: symbol offset overflow for '%s'", in->path, s->name);
        t->value += base[s->sec];
    }
}

static void merge_input(Object *out, Object *in) {
    size_t base[SEC_COUNT];
    for (int i = 1; i < SEC_COUNT; i++) {
        Section *from = &in->sec[i];
        Section *to = &out->sec[i];
        size_t align = from->align ? from->align : 1;
        base[i] = section_alloc(out, i, nobits(i) ? from->buf.len : 0, align);
        if (!nobits(i) && from->buf.len) {
            if (from->buf.len > INT32_MAX - base[i])
                fatal("%s: section too large for the small code model", in->path);
            append(&to->buf, from->buf.data, from->buf.len);
        }
    }

    for (int i = 0; i < in->symbols.len; i++) {
        Symbol *s = in->symbols.data[i];
        if (s->sec != SEC_UNDEF || s->referenced)
            merge_symbol(out, in, s, base);
    }
    for (int i = 1; i < SEC_COUNT; i++) {
        Vec *relocs = &in->sec[i].relocs;
        for (int j = 0; j < relocs->len; j++) {
            Reloc *r = relocs->data[j];
            if (!r->sym || !r->sym->resolved || r->offset >= in->sec[i].buf.len)
                fatal("%s: invalid relocation in input object", in->path);
            relocate(out, i, base[i] + r->offset, r->type, r->sym->resolved, r->addend);
        }
    }
}

static void array_bound(Object *out, const char *name, int sec, bool end) {
    Symbol *s = map_get(&out->globals, name);
    if (!s || s->sec != SEC_UNDEF) return;
    s->sec = sec;
    s->visibility = VIS_HIDDEN;
    s->value = end ? out->sec[sec].buf.len : 0;
}

Object *merge_objects(Link *link) {
    Object *out = new_object("<linked>");
    for (int i = 0; i < link->inputs.len; i++)
        merge_input(out, link->inputs.data[i]);

    /* Do not allocate tentative objects until every real definition has
       been considered. Common symbol values encode alignment, not offsets. */
    for (int i = 0; i < out->symbols.len; i++) {
        Symbol *s = out->symbols.data[i];
        s->aux = NULL;
        if (!link->relocatable && s->sec == SEC_COMMON) {
            size_t align = s->value ? s->value : 1;
            if (align & (align - 1))
                fatal("invalid alignment for common symbol '%s'", s->name);
            s->sec = s->kind == SYM_TLS ? SEC_TBSS : SEC_BSS;
            if (s->kind != SYM_TLS) s->kind = SYM_OBJECT;
            s->value = section_alloc(out, s->sec, s->size, align);
        }
    }
    if (link->relocatable) return out;
    array_bound(out, "__init_array_start", SEC_INIT, false);
    array_bound(out, "__init_array_end", SEC_INIT, true);
    array_bound(out, "__fini_array_start", SEC_FINI, false);
    array_bound(out, "__fini_array_end", SEC_FINI, true);
    Symbol *handle = map_get(&out->globals, "__dso_handle");
    if (link->shared && !handle && (map_get(&out->globals, "atexit") ||
                                   map_get(&out->globals, "at_quick_exit")))
        handle = symbol(out, "__dso_handle", false);
    if (handle && handle->sec == SEC_UNDEF) {
        handle->visibility = VIS_HIDDEN;
        handle->kind = SYM_OBJECT;
        handle->sec = SEC_DATA;
        handle->size = 8;
        handle->value = section_alloc(out, SEC_DATA, 8, 8);
        if (link->shared)
            relocate(out, SEC_DATA, handle->value, REL_64, handle, 0);
    }
    return out;
}

/* Standard ar. Header fields are space-padded fixed-width ASCII. Offsets in
   GNU's symbol index point to the member *header* and are big endian. */
typedef struct {
    size_t offset;
    const unsigned char *data;
    size_t size;
    const char *name;
    Object *obj;
    bool loaded;
} Member;

typedef struct {
    const char *name;
    Member *first;
    Vec more;                /* additional definitions in archive order */
    Symbol *definition;      /* best symbol among inputs selected so far */
    bool requested;
} Provider;

typedef struct {
    const char *path;
    Vec *libs;               /* shared objects preceding this archive */
    Vec members;             /* Member *, ordered by header offset */
    Map providers;           /* name -> Provider * */
    Vec requests;            /* Provider *, in input order */
} Archive;

static void offer(Archive *a, const char *name, Member *m) {
    Provider *p = map_get(&a->providers, name);
    if (p) {
        push(&p->more, m);
        return;
    }
    p = NEW(Provider);
    p->name = name;
    p->first = m;
    map_set(&a->providers, name, p);
}

static size_t ar_number(const char *path, const char *p, size_t n) {
    size_t value = 0;
    size_t i = 0;
    while (i < n && p[i] >= '0' && p[i] <= '9') {
        unsigned d = p[i] - '0';
        if (value > (SIZE_MAX - d) / 10)
            fatal("%s: archive field too large", path);
        value = value * 10 + d;
        i++;
    }
    if (i == 0) fatal("%s: missing numeric archive field", path);
    while (i < n && p[i] == ' ') i++;
    if (i != n) fatal("%s: invalid numeric archive field", path);
    return value;
}

static size_t ar_be(const unsigned char *p, int width) {
    size_t value = 0;
    for (int j = 0; j < width; j++) value = (value << 8) | p[j];
    return value;
}

static Member *member_at(Archive *a, size_t offset) {
    int lo = 0, hi = a->members.len;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        Member *m = a->members.data[mid];
        if (m->offset == offset) return m;
        if (m->offset < offset) lo = mid + 1;
        else hi = mid;
    }
    fatal("%s: archive index points outside a member", a->path);
}

static void read_index(Archive *a, const unsigned char *p, size_t len, int width) {
    if (len < (size_t)width) fatal("%s: truncated archive index", a->path);
    size_t count = ar_be(p, width);
    if (count > (len - width) / width)
        fatal("%s: truncated archive symbol offsets", a->path);

    const char *name = (const char *)p + (count + 1) * width;
    const char *end = (const char *)p + len;
    Member *m = NULL;
    for (size_t i = 0; i < count; i++) {
        size_t offset = ar_be(p + (i + 1) * width, width);
        if (!m || m->offset != offset) m = member_at(a, offset);
        const char *z = memchr(name, 0, (size_t)(end - name));
        if (!z) fatal("%s: truncated archive symbol name", a->path);
        offer(a, name, m);
        name = z + 1;
    }
}

static Object *load_member(Archive *a, Member *m) {
    if (!m->obj)
        m->obj = read_obj(format("%s(%s)", a->path, m->name), m->data, m->size);
    return m->obj;
}

/* An archive created with ar S, or one with a BSD index, can still be
   searched by inspecting each member's global definitions once. */
static void index_members(Archive *a) {
    for (int i = 0; i < a->members.len; i++) {
        Object *o = load_member(a, a->members.data[i]);
        for (int j = 0; j < o->symbols.len; j++) {
            Symbol *s = o->symbols.data[j];
            if (!s->local && s->sec) offer(a, s->name, a->members.data[i]);
        }
    }
}

static void request(Archive *a, Provider *p, bool must_be_local) {
    if (!p || p->requested) return;
    /* An earlier DSO satisfies ordinary references. A hidden reference
       must still resolve inside the executable. */
    if (!must_be_local && !p->definition) {
        for (int i = 0; i < a->libs->len; i++)
            if (library_symbol(a->libs->data[i], p->name)) return;
    }
    p->requested = true;
    push(&a->requests, p);
}

static void note_symbols(Archive *a, Object *o) {
    for (int j = 0; j < o->symbols.len; j++) {
        Symbol *s = o->symbols.data[j];
        if (s->local || (!s->sec && !s->referenced)) continue;
        Provider *p = map_get(&a->providers, s->name);
        if (!p) continue;
        if (s->sec && (!p->definition || strength(s) > strength(p->definition)))
            p->definition = s;
        if (!s->weak && (!s->sec || s->sec == SEC_COMMON)) request(a, p, s->visibility != VIS_DEFAULT);
    }
}

void add_archive(Link *link, const char *path, const unsigned char *data, size_t len, bool whole) {
    if (len < 8 || memcmp(data, "!<arch>\n", 8))
        fatal("%s: expected a standard ar archive", path);

    Archive a = {0};
    a.path = path;
    a.libs = &link->libs;
    const unsigned char *index = NULL;
    size_t index_len = 0;
    int width = 4;
    const char *names = NULL;
    size_t names_len = 0;
    for (size_t off = 8; off < len;) {
        const char *h = (const char *)data + off;
        if (len - off < 60 || h[58] != '`' || h[59] != '\n')
            fatal("%s: malformed archive member at byte %zu", path, off);
        size_t n = ar_number(path, h + 48, 10);
        if (n > len - off - 60)
            fatal("%s: truncated archive member at byte %zu", path, off);
        const unsigned char *p = data + off + 60;
        size_t start = off;
        off += n + 60;
        if (off < len) off += off & 1;
        if (!memcmp(h, "/ ", 2) || !memcmp(h, "/SYM64/ ", 8)) {
            index = p;
            index_len = n;
            width = h[1] == ' ' ? 4 : 8;
            continue;
        }
        if (!memcmp(h, "// ", 3)) {
            names = (const char *)p;
            names_len = n;
            continue;
        }

        /* GNU long-name references, BSD inline names, or a short name. */
        const char *name;
        if (h[0] == '/') {
            size_t k = ar_number(path, h + 1, 15);
            if (k >= names_len) fatal("%s: invalid archive name offset", path);
            const char *end = memchr(names + k, '\n', names_len - k);
            if (!end) fatal("%s: unterminated archive name", path);
            if (end > names + k && end[-1] == '/') end--;
            name = copystr(names + k, (size_t)(end - names - k));
        } else if (!memcmp(h, "#1/", 3)) {
            size_t k = ar_number(path, h + 3, 13);
            if (k > n) fatal("%s: truncated BSD archive name", path);
            name = copystr((const char *)p, k);
            n -= k;
            p += k;
        } else {
            int k = 16;
            while (k && h[k - 1] == ' ') k--;
            if (k && h[k - 1] == '/') k--;
            name = copystr(h, k);
        }
        if (!strncmp(name, "__.SYMDEF", 9)) continue;
        Member *m = NEW(Member);
        m->offset = start;
        m->data = p;
        m->size = n;
        m->name = name;
        push(&a.members, m);
    }
    if (whole) {
        for (int i = 0; i < a.members.len; i++)
            push(&link->inputs, load_member(&a, a.members.data[i]));
        return;
    }

    if (index) read_index(&a, index, index_len, width);
    else index_members(&a);
    if (!a.providers.len) return;

    /* Processing a member may create requests for earlier members. Keep
       extending this queue until all transitive dependencies are satisfied. */
    for (int i = 0; i < link->inputs.len; i++)
        note_symbols(&a, link->inputs.data[i]);
    Vec imports = {0};
    for (int i = 0; i < link->libs.len; i++)
        library_requests(link->libs.data[i], &imports);
    for (int i = 0; i < imports.len; i++)
        request(&a, map_get(&a.providers, imports.data[i]), false);
    if (!link->relocatable || link->entry)
        request(&a, map_get(&a.providers, link->entry ? link->entry : "_start"), true);
    for (int i = 0; i < a.requests.len; i++) {
        Provider *p = a.requests.data[i];
        for (int j = 0; j <= p->more.len; j++) {
            /* A common symbol is already a definition. Only a strong,
               non-tentative definition can pull in another member for it. */
            if (p->definition && p->definition->sec != SEC_COMMON) break;
            Member *m = j ? p->more.data[j - 1] : p->first;
            if (m->loaded) continue;
            Object *o = load_member(&a, m);
            Symbol *s = map_get(&o->globals, p->name);
            if (!s || !s->sec || (p->definition && strength(s) != STRONG_DEF)) continue;
            m->loaded = true;
            push(&link->inputs, o);
            note_symbols(&a, o);
        }
    }
}
