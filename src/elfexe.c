/* Linux x86-64 final linker. PIEs and DSOs use image-relative addresses,
   with a loader relocation for each absolute pointer into that image.
   Imports bind eagerly before the GOT becomes read-only. */
#include "object.h"
#include "elf.h"

enum {
    INTERP = SEC_COUNT, HASH, DYNSYM, DYNSTR, RELA, PLT, DYNAMIC, GOT,
    SYMTAB, STRTAB, SHSTRTAB, VERSYM, VERNEED, TCB, NSECS,
    PAGE = 4096
};

typedef struct {
    int sec, kind;              /* final definition, including linker-created ones */
    size_t offset, size;
    bool got_ref, direct, canonical, imported;
    bool loader_slot, loader_pointers, header, local_tls;
    unsigned pointers;          /* absolute addresses in writable sections */
    size_t slot, target;        /* GOT reference and loader-owned slot */
    size_t stub;                /* PLT offset + 1, distinct from a DSO definition */
    unsigned dynid, dynname;
    Elf64_Versym version;
} Binding;

typedef struct Version Version;
struct Version {
    Version *next;
    const char *name;
    Elf64_Versym index;
};

typedef struct {
    Link *link;
    Object *obj;
    Buf data[NSECS];
    Elf64_Shdr sh[NSECS];       /* indexed by our internal section numbers */
    unsigned index[NSECS];      /* section number in ELF output */
    Elf64_Ehdr eh;
    Elf64_Phdr ph[9];
    size_t base, pos, load_align;
    size_t bss_align;
    size_t tls_align, tls_size, tls_span, tls_entry;
    unsigned ndyn, nrela, runpath, soname;
    unsigned nrelative, next_relative;
    bool rodata_relro, variable_base, static_tls;
    unsigned *needed;
    Version **versions;         /* one list of required ABIs per shared library */
    unsigned nversions, nverneed;
} Image;

/* These tables have known final sizes. The arena already supplies zero-filled
   memory, so no extra growth buffer or clearing pass is necessary. */
static void fixed_table(Buf *b, size_t size) {
    b->data = alloc(size);
    b->cap = b->len = size;
}

static unsigned put_string(Buf *strings, const char *name) {
    if (!name || !*name) return 0;
    size_t off = strings->len;
    append(strings, name, strlen(name) + 1);
    if (strings->len > UINT32_MAX) fatal("executable string table too large");
    return (unsigned)off;
}

static bool uses_got(int type) {
    return type == REL_GOTPCREL || type == REL_GOTPCRELX ||
           type == REL_REX_GOTPCRELX || type == REL_GOTTPOFF;
}

static bool tls_section(int sec) {
    return sec == SEC_TDATA || sec == SEC_TBSS;
}

static bool dwarf_section(int sec) {
    return sec >= SEC_DINFO && sec <= SEC_DLINE;
}

static bool tls_relocation(int type) {
    return type == REL_TPOFF32 || type == REL_TPOFF64 || type == REL_GOTTPOFF;
}

/* Only X relocations permit instruction rewriting. A definition in the
   executable has a fixed address, so its GOT load can become LEA and an
   indirect call can branch directly. Keeping the instruction length avoids
   changing offsets, branch displacements and subsequent relocations. */
static void relax_access(Buf *code, Reloc *r) {
    if (r->sym->weak || r->sym->sec <= SEC_UNDEF || r->sym->sec >= SEC_COUNT ||
        r->addend != -4 || r->offset < 2 || r->offset > code->len) return;
    unsigned char *p = code->data + r->offset;
    if (r->type == REL_REX_GOTPCRELX && r->offset >= 3 &&
        (p[-3] & 0xfb) == 0x48 && p[-2] == 0x8b && (p[-1] & 0xc7) == 5) {
        p[-2] = 0x8d;
        r->type = REL_PC32;
    } else if (r->type == REL_GOTPCRELX && p[-2] == 0xff &&
               (p[-1] == 0x15 || p[-1] == 0x25)) {
        p[-2] = 0x67; /* redundant address-size prefix */
        p[-1] = p[-1] == 0x15 ? 0xe8 : 0xe9;
        r->type = REL_PC32;
    }
}

static Symbol *external(Image *x, const char *name, int *provider) {
    for (int i = 0; i < x->link->libs.len; i++) {
        Symbol *e = library_symbol(x->link->libs.data[i], name);
        if (e) {
            if (provider) *provider = i;
            return e;
        }
    }
    return NULL;
}

static void dyn_symbol(Image *x, Symbol *s) {
    Binding *b = s->aux;
    b->dynid = ++x->ndyn; /* symbol zero is reserved */
    b->dynname = put_string(&x->data[DYNSTR], s->name);
    b->version = VER_NDX_GLOBAL;
}

/* Without a version requirement, ld.so may choose a compatibility symbol
   instead of the default implementation found by the static linker. */
static Elf64_Versym require_version(Image *x, int lib, const char *name) {
    Version *head = x->versions[lib];
    for (Version *v = head; v; v = v->next)
        if (!strcmp(v->name, name)) return v->index;
    if (!head) x->nverneed++;
    if (++x->nversions >= 0x7fff) fatal("too many symbol versions");
    Version *v = NEW(Version);
    v->next = head;
    v->name = name;
    v->index = x->nversions + 1; /* 0 local, 1 unversioned */
    x->versions[lib] = v;
    return v->index;
}

static size_t got_slot(Image *x) {
    size_t off = x->data[GOT].len;
    zeros(&x->data[GOT], 8);
    return off;
}

/* A RIP-relative reference to a shared object cannot be redirected to a GOT
   slot without changing the instruction. Give the object an address in our
   BSS, exported under its original name, and request a loader copy. */
static void copy_object(Image *x, Symbol *s, Symbol *def, int provider) {
    if (def->visibility == VIS_PROTECTED)
        fatal("cannot copy protected object '%s' into executable, use PIC", def->name);
    Binding *b = s->aux;
    size_t align = 1;
    while (align < PAGE && !(def->value & align) && (def->value || align < def->size))
        align *= 2;
    if (x->bss_align < align) x->bss_align = align;
    b->sec = SEC_BSS;
    b->offset = align_up(x->data[SEC_BSS].len, align);
    b->size = def->size;
    if (b->offset > SIZE_MAX - b->size) fatal("BSS size overflow");
    x->data[SEC_BSS].len = b->offset + b->size;
    s->weak = def->weak;
    x->nrela++;

    /* Shared code may use a different public name for the very same object
       (for example libc updates __environ, also exported as environ). All
       those names must designate the single copy in the executable. */
    Vec aliases = {0};
    library_aliases(x->link->libs.data[provider], def, &aliases);
    for (int i = 0; i < aliases.len; i++) {
        Symbol *alias = aliases.data[i];
        int owner;
        if (!external(x, alias->name, &owner) || owner != provider) continue;
        Symbol *t = symbol(x->obj, alias->name, false);
        if (t->sec != SEC_UNDEF || t->visibility != VIS_DEFAULT) continue;
        if (!t->aux) t->aux = NEW(Binding);
        Binding *other = t->aux;
        if (other->dynid) continue;
        other->kind = SYM_OBJECT;
        other->sec = SEC_BSS;
        other->offset = b->offset;
        other->size = b->size;
        t->weak = alias->weak;
        dyn_symbol(x, t);
        if (alias->version) other->version = require_version(x, owner, alias->version);
    }
}

static void reserve_stub(Image *x, Binding *b) {
    b->stub = x->data[PLT].len + 1;
    zeros(&x->data[PLT], 8);
}

static void dynamic_refs(Image *x, Binding *b) {
    /* A pointer initializer in writable memory can be resolved by the loader
       directly, without forcing a copy or a canonical function stub. */
    if (b->pointers && !b->canonical) {
        b->loader_pointers = true;
        x->nrela += b->pointers;
    }
    if (!b->direct && !b->got_ref) return;
    x->nrela++;
    b->loader_slot = true;
    b->target = got_slot(x);
    if (b->direct) {
        reserve_stub(x, b);
        if (b->imported) {
            b->sec = PLT;
            b->offset = b->stub - 1;
        }
    }
    /* Ordinary indirect calls and direct calls can share a slot. If a
       function's address is taken directly, its PLT stub becomes canonical.
       A GOT load of that address must return the same pointer. */
    if (!b->canonical) {
        b->slot = b->target;
        b->got_ref = false; /* the loader will fill this slot */
    }
}

static void import_symbol(Image *x, Symbol *s, Symbol *def, int provider) {
    if (def->kind == SYM_TLS && s->kind != SYM_TLS)
        fatal("non-TLS reference to shared library TLS symbol '%s'", s->name);
    if (s->kind == SYM_TLS && def->kind != SYM_TLS)
        fatal("TLS reference to non-TLS shared library symbol '%s'", s->name);
    Binding *b = s->aux;
    b->imported = true;
    b->kind = def->kind == SYM_NOTYPE ? s->kind : def->kind;
    dyn_symbol(x, s);
    if (def->version) b->version = require_version(x, provider, def->version);
    if (b->direct && b->kind != SYM_FUNC) {
        if (x->link->shared)
            fatal("cannot copy '%s' into a shared library, rebuild with -fPIC", s->name);
        copy_object(x, s, def, provider);
        return;
    }
    dynamic_refs(x, b);
}

static bool boundary(Image *x, Symbol *s) {
    Binding *b = s->aux;
    const char *name = s->name;
    if (!strcmp(name, "_GLOBAL_OFFSET_TABLE_")) {
        b->sec = GOT;
        if (!x->data[GOT].len) got_slot(x);
    } else if (!strcmp(name, "_DYNAMIC") && !x->link->standalone) {
        b->sec = DYNAMIC;
    } else if (!strcmp(name, "__ehdr_start")) {
        b->sec = SEC_ABS;
        b->offset = x->base;
        b->header = true;
    } else if (!strcmp(name, "__bss_start")) {
        b->sec = SEC_BSS;
    } else if (!strcmp(name, "_end") || !strcmp(name, "end")) {
        b->sec = SEC_BSS;
        b->offset = x->data[SEC_BSS].len;
    } else if (!strcmp(name, "_edata") || !strcmp(name, "edata")) {
        b->sec = SEC_DATA;
        b->offset = x->data[SEC_DATA].len;
    } else if (!strcmp(name, "_etext") || !strcmp(name, "etext")) {
        b->sec = SEC_TEXT;
        b->offset = x->data[SEC_TEXT].len;
    } else {
        return false;
    }
    return true;
}

/* A linked DSO can call back into the executable. Publish just the definitions
   that satisfy its imports unless the driver has requested every definition. */
static void export_callbacks(Image *x) {
    Vec imports = {0};
    for (int i = 0; i < x->link->libs.len; i++) {
        imports.len = 0;
        library_imports(x->link->libs.data[i], &imports);
        for (int j = 0; j < imports.len; j++) {
            Symbol *s = map_get(&x->obj->globals, imports.data[j]);
            if (!s || symbol_hidden(s) || s->sec == SEC_UNDEF || dwarf_section(s->sec)) continue;
            Binding *b = s->aux;
            if (!b->dynid) dyn_symbol(x, s);
        }
    }
}

static void prepare_tls(Image *x);

/* A load bias applies to the mapped image (including __ehdr_start).
   It does not apply to a thread offset, a true absolute constant, or
   the null value of an unresolved weak symbol. */
static bool image_address(Binding *b) {
    return b->header || (b->sec != SEC_UNDEF && b->sec != SEC_ABS && !tls_section(b->sec));
}

/* A DSO can provide a definition and still have its references bound to
   an earlier definition in the process. Only non-interposable references
   can be relaxed to direct calls or LEAs. */
static bool interposable(Link *link, Symbol *s) {
    return link->shared && !s->local && s->visibility == VIS_DEFAULT &&
           (!s->sec || (!link->symbolic && !(link->symbolic_functions && s->kind == SYM_FUNC)));
}

static void bind_library(Image *x) {
    for (int i = 0; i < x->obj->symbols.len; i++) {
        Symbol *s = x->obj->symbols.data[i];
        Binding *b = s->aux;
        if (dwarf_section(s->sec)) continue;
        if (s->sec && !s->local && !symbol_hidden(s))
            dyn_symbol(x, s);
        if (!b->direct && !b->got_ref && !b->pointers) continue;
        if (!s->sec && !s->local && boundary(x, s)) continue;
        if (!s->sec && (s->local || s->visibility != VIS_DEFAULT)) {
            if (!s->weak || s->local)
                fatal("undefined non-public symbol '%s' in shared library", s->name);
            continue;
        }
        if (s->kind == SYM_TLS && b->got_ref) x->static_tls = true;
        if (!interposable(x->link, s)) {
            if (s->kind == SYM_TLS && b->got_ref) {
                /* The loader chooses the DSO's TLS offset even when the
                   object is local. Use symbol zero plus its block offset. */
                b->local_tls = b->loader_slot = true;
                b->target = b->slot = got_slot(x);
                b->got_ref = false;
                x->nrela++;
            }
            continue;
        }
        if (b->canonical)
            fatal("non-PIC reference to '%s' in shared library, rebuild with -fPIC", s->name);
        if (s->sec) {
            dynamic_refs(x, b);
        } else {
            int provider = -1;
            Symbol *def = external(x, s->name, &provider);
            Symbol missing = {0};
            if (!def) {
                if (x->link->no_undefined && !s->weak)
                    fatal("undefined reference to '%s'", s->name);
                /* An executable or a previously loaded DSO can supply
                   this import, including a plugin's application hooks. */
                missing.kind = b->direct ? SYM_FUNC : b->kind;
                def = &missing;
            }
            import_symbol(x, s, def, provider);
        }
    }
}

static void bind_executable(Image *x) {
    Object *o = x->obj;
    /* Resolve direct accesses first. A COPY may supply several aliases,
       including symbols otherwise referenced solely through the GOT. */
    if (!x->link->export_dynamic) export_callbacks(x);
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < o->symbols.len; i++) {
            Symbol *s = o->symbols.data[i];
            Binding *b = s->aux;
            if (symbol_hidden(s) || s->local || b->dynid || dwarf_section(s->sec)) continue;
            if (s->sec != SEC_UNDEF) {
                if (!pass && (x->link->export_dynamic || external(x, s->name, NULL)))
                    dyn_symbol(x, s);
            } else if (s->visibility == VIS_DEFAULT &&
                       (pass == 0 ? b->direct : (b->got_ref || b->pointers))) {
                int provider;
                Symbol *def = external(x, s->name, &provider);
                if (def) import_symbol(x, s, def, provider);
                else if (x->variable_base && s->weak && b->direct && !b->canonical) {
                    /* A guarded weak call still needs a reachable PLT stub.
                       Its slot and address references can resolve to null. */
                    Symbol weak = {.kind = SYM_FUNC};
                    import_symbol(x, s, &weak, -1);
                }
            }
        }
    }
}

/* Discover every use first. A single direct reference can change the strategy
   needed for all references to the same symbol. */
static void bind_symbols(Image *x) {
    Object *o = x->obj;
    bool dynamic = !x->link->standalone;
    bool variable = x->variable_base;
    Binding *bindings = ARRAY(Binding, o->symbols.len);
    for (int i = 0; i < o->symbols.len; i++) {
        Symbol *s = o->symbols.data[i];
        Binding *b = &bindings[i];
        s->aux = b;
        b->sec = s->sec;
        b->offset = s->value;
        b->size = s->size;
        b->kind = s->kind;
        if (tls_section(s->sec) && s->kind != SYM_SECTION) {
            b->kind = SYM_TLS;
            /* GNU zero-sized TLS objects still need a valid thread pointer. */
            if (!x->data[SEC_TDATA].len && !x->data[SEC_TBSS].len)
                x->data[SEC_TBSS].len = 1;
        }
        if (b->kind == SYM_TLS && s->sec != SEC_UNDEF && !tls_section(s->sec))
            fatal("thread-local symbol '%s' has a non-TLS definition", s->name);
    }
    prepare_tls(x);
    for (int sec = 1; sec < SEC_COUNT; sec++) {
        /* Debug references describe existing code. They must never request
           a GOT slot, import, canonical function address or COPY relocation. */
        if (dwarf_section(sec)) continue;
        Vec *refs = &o->sec[sec].relocs;
        for (int i = 0; i < refs->len; i++) {
            Reloc *r = refs->data[i];
            Binding *b = r->sym->aux;
            if (dwarf_section(b->sec))
                fatal("runtime reference to debug symbol '%s'", r->sym->name);
            if (x->link->shared && (r->type == REL_TPOFF32 || r->type == REL_TPOFF64))
                fatal("local-exec TLS for '%s' in shared library, rebuild with -fPIC", r->sym->name);
            if (tls_relocation(r->type) && b->sec == SEC_UNDEF &&
                (!dynamic || r->type != REL_GOTTPOFF))
                fatal("undefined thread-local symbol '%s' (use -fPIC for shared library TLS)",
                      r->sym->name);
            if (tls_relocation(r->type) != (tls_section(b->sec) || b->kind == SYM_TLS))
                fatal("TLS relocation mismatch for '%s'", r->sym->name);
            if (sec == SEC_TEXT && (r->type == REL_REX_GOTPCRELX || r->type == REL_GOTPCRELX) &&
                !interposable(x->link, r->sym))
                relax_access(&x->data[sec], r);
            if (uses_got(r->type)) {
                b->got_ref = true;
            } else if (dynamic && r->type == REL_64 && (variable || b->sec == SEC_UNDEF) &&
                       (sec == SEC_DATA || sec == SEC_INIT || sec == SEC_FINI ||
                        sec == SEC_TDATA || (variable && sec == SEC_RODATA))) {
                b->pointers++;
                if (sec == SEC_RODATA) x->rodata_relro = true;
            } else {
                b->direct = true;
                if (r->type != REL_PLT32) b->canonical = true;
            }
        }
    }
    if (x->link->shared) bind_library(x);
    else if (dynamic) bind_executable(x);
    /* COPY relocations have now fixed the final BSS size. */
    for (int i = 0; i < o->symbols.len; i++) {
        Symbol *s = o->symbols.data[i];
        Binding *b = s->aux;
        /* A non-public undefined weak symbol remains null in both PIEs
           and DSOs. Guarded calls need a reachable stub with a zero GOT
           slot even though no other module can supply a definition. */
        if (variable && b->sec == SEC_UNDEF && !b->imported && s->weak &&
            b->direct && !b->canonical) {
            reserve_stub(x, b);
            b->target = b->slot = got_slot(x);
            b->got_ref = false;
        }
        if (b->got_ref) b->slot = got_slot(x);
        if (b->sec == SEC_UNDEF && b->kind == SYM_TLS && b->got_ref && !b->imported)
            fatal("undefined thread-local symbol '%s'", s->name);
        if (b->sec == SEC_UNDEF && !b->imported && (b->direct || b->got_ref || b->pointers) &&
            (s->local || !boundary(x, s)) && !s->weak)
            fatal("undefined reference to '%s'", s->name);
        if (variable && image_address(b))
            x->nrelative += b->got_ref + (b->loader_pointers ? 0 : b->pointers);
    }
    x->nrela += x->nrelative;
}

static uint32_t elf_hash(const char *name) {
    uint32_t h = 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
        h = (h << 4) + *p;
        uint32_t high = h & 0xf0000000;
        h = (h ^ (high >> 24)) & ~high;
    }
    return h;
}

static void make_versions(Image *x) {
    if (!x->nverneed) return;
    fixed_table(&x->data[VERSYM], (x->ndyn + 1) * sizeof(Elf64_Versym));
    unsigned left = x->nverneed;
    for (int i = 0; i < x->link->libs.len; i++) {
        Version *head = x->versions[i];
        if (!head) continue;
        Elf64_Verneed need = {0};
        need.vn_version = VER_NEED_CURRENT;
        need.vn_file = x->needed[i];
        need.vn_aux = sizeof(need);
        for (Version *v = head; v; v = v->next) need.vn_cnt++;
        if (--left) need.vn_next = sizeof(need) + need.vn_cnt * sizeof(Elf64_Vernaux);
        append(&x->data[VERNEED], &need, sizeof(need));
        for (Version *v = head; v; v = v->next) {
            Elf64_Vernaux aux = {0};
            aux.vna_hash = elf_hash(v->name);
            aux.vna_other = v->index;
            aux.vna_name = put_string(&x->data[DYNSTR], v->name);
            if (v->next) aux.vna_next = sizeof(aux);
            append(&x->data[VERNEED], &aux, sizeof(aux));
        }
    }
}

/* The ELF SysV hash includes the null symbol and uses zero to end chains. */
static void make_hash(Image *x) {
    unsigned nchain = x->ndyn + 1;
    unsigned nbucket = (nchain / 2) | 1;
    fixed_table(&x->data[HASH], (2 + (size_t)nbucket + nchain) * 4);
    uint32_t *words = (uint32_t *)x->data[HASH].data;
    words[0] = nbucket;
    words[1] = nchain;
    uint32_t *buckets = words + 2, *chain = buckets + nbucket;
    for (int i = 0; i < x->obj->symbols.len; i++) {
        Symbol *s = x->obj->symbols.data[i];
        Binding *b = s->aux;
        if (!b->dynid) continue;
        unsigned bucket = elf_hash(s->name) % nbucket;
        chain[b->dynid] = buckets[bucket];
        buckets[bucket] = b->dynid;
    }
}

static void tag(Image *x, int key, size_t value) {
    Elf64_Dyn item;
    item.d_tag = key;
    item.d_un.d_val = value;
    append(&x->data[DYNAMIC], &item, sizeof(item));
}

/* Called once to size the dynamic table and once to fill in final addresses. */
static void dynamic_table(Image *x) {
    x->data[DYNAMIC].len = 0;
    for (int i = 0; i < x->link->libs.len; i++)
        tag(x, DT_NEEDED, x->needed[i]);
    if (x->soname) tag(x, DT_SONAME, x->soname);
    if (x->runpath) tag(x, DT_RUNPATH, x->runpath);
    tag(x, DT_HASH, x->sh[HASH].sh_addr);
    tag(x, DT_STRTAB, x->sh[DYNSTR].sh_addr);
    tag(x, DT_STRSZ, x->data[DYNSTR].len);
    tag(x, DT_SYMTAB, x->sh[DYNSYM].sh_addr);
    tag(x, DT_SYMENT, sizeof(Elf64_Sym));
    if (x->nverneed) {
        tag(x, DT_VERSYM, x->sh[VERSYM].sh_addr);
        tag(x, DT_VERNEED, x->sh[VERNEED].sh_addr);
        tag(x, DT_VERNEEDNUM, x->nverneed);
    }
    if (x->nrela) {
        tag(x, DT_RELA, x->sh[RELA].sh_addr);
        tag(x, DT_RELASZ, x->data[RELA].len);
        tag(x, DT_RELAENT, sizeof(Elf64_Rela));
        if (x->nrelative) tag(x, DT_RELACOUNT, x->nrelative);
    }
    if (x->data[SEC_INIT].len) {
        tag(x, DT_INIT_ARRAY, x->sh[SEC_INIT].sh_addr);
        tag(x, DT_INIT_ARRAYSZ, x->data[SEC_INIT].len);
    }
    if (x->data[SEC_FINI].len) {
        tag(x, DT_FINI_ARRAY, x->sh[SEC_FINI].sh_addr);
        tag(x, DT_FINI_ARRAYSZ, x->data[SEC_FINI].len);
    }
    if (!x->link->shared) tag(x, DT_DEBUG, 0);
    tag(x, DT_FLAGS, DF_BIND_NOW | (x->static_tls ? DF_STATIC_TLS : 0));
    if (x->link->pie) tag(x, DT_FLAGS_1, DF_1_PIE | DF_1_NOW);
    tag(x, DT_NULL, 0);
}

static void prepare_dynamic(Image *x) {
    Link *link = x->link;
    if (!link->shared) {
        const char *interp = link->interp ? link->interp : "/lib64/ld-linux-x86-64.so.2";
        append(&x->data[INTERP], interp, strlen(interp) + 1);
    }
    x->needed = ARRAY(unsigned, link->libs.len);
    for (int i = 0; i < link->libs.len; i++) {
        Library *lib = link->libs.data[i];
        x->needed[i] = put_string(&x->data[DYNSTR], lib->name);
    }
    x->runpath = put_string(&x->data[DYNSTR], link->runpath);
    x->soname = put_string(&x->data[DYNSTR], link->soname);
    fixed_table(&x->data[DYNSYM], (x->ndyn + 1) * sizeof(Elf64_Sym));
    fixed_table(&x->data[RELA], x->nrela * sizeof(Elf64_Rela));
    make_versions(x);
    make_hash(x);
    dynamic_table(x);
}

static void place(Image *x, int id, const char *name, unsigned type,
                  unsigned flags, size_t align, size_t entsize) {
    if (!align) align = 1;
    Elf64_Shdr *h = &x->sh[id];
    x->index[id] = x->eh.e_shnum++;
    h->sh_name = put_string(&x->data[SHSTRTAB], name);
    h->sh_type = type;
    h->sh_flags = flags;
    h->sh_addralign = align;
    h->sh_entsize = entsize;
    h->sh_offset = align_up(x->pos, align);
    if (flags & SHF_ALLOC) h->sh_addr = x->base + h->sh_offset;
    h->sh_size = x->data[id].len;
    if (h->sh_size > SIZE_MAX - h->sh_offset - x->base) fatal("image too large");
    /* The symbol and section tables may occupy the file offset where the
       loader begins zero-filling memory. */
    if (type != SHT_NOBITS) x->pos = h->sh_offset + h->sh_size;
}

static void input_section(Image *x, int id, const char *name, unsigned type, unsigned flags) {
    size_t align = id == SEC_BSS ? x->bss_align : x->obj->sec[id].align;
    size_t elem = id == SEC_INIT || id == SEC_FINI ? 8 : 0;
    if (elem && align < elem) align = elem;
    place(x, id, name, type, flags | SHF_ALLOC, align, elem);
}

static void segment(Image *x, int type, unsigned flags, size_t off, size_t filesz,
                    size_t memsz, size_t align) {
    Elf64_Phdr *p = &x->ph[x->eh.e_phnum++];
    p->p_type = type;
    p->p_flags = flags;
    p->p_offset = off;
    if (type != PT_GNU_STACK) p->p_vaddr = p->p_paddr = x->base + off;
    p->p_filesz = filesz;
    p->p_memsz = memsz;
    p->p_align = type == PT_LOAD ? x->load_align : align;
}

static void section_segment(Image *x, int id, int type, unsigned flags) {
    Elf64_Shdr *h = &x->sh[id];
    segment(x, type, flags, h->sh_offset, h->sh_size, h->sh_size, h->sh_addralign);
}

/* With no dynamic loader, the main thread uses the image's writable TLS
   template in place. Install its thread pointer before entering the original
   startup code, leaving the kernel's initial stack untouched. */
static const unsigned char tls_boot[] = {
    0x48, 0xbe, 0, 0, 0, 0, 0, 0, 0, 0,  /* movabs $tcb, %rsi */
    0x48, 0x89, 0x36,                     /* mov %rsi, (%rsi) */
    0x48, 0x89, 0x76, 0x10,               /* mov %rsi, 16(%rsi) */
    0xbf, 0x02, 0x10, 0, 0,               /* ARCH_SET_FS */
    0xb8, 158, 0, 0, 0, 0x0f, 0x05,      /* syscall: arch_prctl */
    0x85, 0xc0, 0x0f, 0x84, 0, 0, 0, 0   /* test %eax,%eax; jz entry */
};

static void prepare_tls(Image *x) {
    if (!x->data[SEC_TDATA].len && !x->data[SEC_TBSS].len) return;
    x->tls_align = 16;
    size_t a = x->obj->sec[SEC_TDATA].align, b = x->obj->sec[SEC_TBSS].align;
    if (a > x->tls_align) x->tls_align = a;
    if (b > x->tls_align) x->tls_align = b;
    if (!x->link->standalone) return;
    static const unsigned char fail[] = {
        0xbf, 127, 0, 0, 0, 0xb8, 60, 0, 0, 0, 0x0f, 0x05, 0x0f, 0x0b /* exit(127); ud2 */
    };
    Buf *text = &x->data[SEC_TEXT];
    x->tls_entry = text->len;
    append(text, tls_boot, sizeof(tls_boot));
    append(text, fail, sizeof(fail));
}

/* AMD64 TLS variant II places the executable's block immediately before
   the thread pointer. Align the template itself so its first-byte bias is
   zero. The rounded-up span includes any trailing padding before the TCB. */
static void place_tls(Image *x) {
    place(x, SEC_TDATA, ".tdata", SHT_PROGBITS, SHF_WRITE | SHF_ALLOC | SHF_TLS,
          x->tls_align, 0);
    input_section(x, SEC_TBSS, ".tbss", SHT_NOBITS, SHF_WRITE | SHF_TLS);
    x->tls_size = x->sh[SEC_TBSS].sh_offset + x->data[SEC_TBSS].len -
                  x->sh[SEC_TDATA].sh_offset;
    x->tls_span = align_up(x->tls_size, x->tls_align);
}

/* Keep headers, code, and writable data in distinct page ranges. The GOT
   and loader metadata precede the mutable data so RELRO can cover full pages. */
static void layout(Image *x) {
    bool dyn = !x->link->standalone;
    bool tls = x->tls_align != 0;
    bool rw = dyn || tls || x->data[SEC_DATA].len || x->data[SEC_BSS].len ||
              x->data[SEC_INIT].len || x->data[SEC_FINI].len || x->data[GOT].len;
    bool interp = dyn && !x->link->shared;
    bool rx = !x->link->shared || x->data[PLT].len || x->data[SEC_TEXT].len;
    unsigned nph = 3 + rx + rw + interp + (dyn ? 2 : 0) + tls;
    Elf64_Ehdr *e = &x->eh;
    memcpy(e->e_ident, ELFMAG, SELFMAG);
    e->e_ident[EI_CLASS] = ELFCLASS64;
    e->e_ident[EI_DATA] = ELFDATA2LSB;
    e->e_ident[EI_VERSION] = EV_CURRENT;
    e->e_type = x->variable_base ? ET_DYN : ET_EXEC;
    e->e_machine = EM_X86_64;
    e->e_version = EV_CURRENT;
    e->e_ehsize = sizeof(*e);
    e->e_phoff = sizeof(*e);
    e->e_phentsize = sizeof(Elf64_Phdr);
    e->e_shentsize = sizeof(Elf64_Shdr);
    e->e_shnum = 1; /* section zero */
    x->pos = e->e_ehsize + nph * e->e_phentsize;
    segment(x, PT_PHDR, PF_R, e->e_phoff, x->pos - e->e_phoff, x->pos - e->e_phoff, 8);
    if (interp) {
        place(x, INTERP, ".interp", SHT_PROGBITS, SHF_ALLOC, 1, 0);
        section_segment(x, INTERP, PT_INTERP, PF_R);
    }
    if (dyn) {
        place(x, DYNSTR, ".dynstr", SHT_STRTAB, SHF_ALLOC, 1, 0);
        place(x, DYNSYM, ".dynsym", SHT_DYNSYM, SHF_ALLOC, 8, sizeof(Elf64_Sym));
        x->sh[DYNSYM].sh_link = x->index[DYNSTR];
        x->sh[DYNSYM].sh_info = 1;
        place(x, HASH, ".hash", SHT_HASH, SHF_ALLOC, 4, 4);
        x->sh[HASH].sh_link = x->index[DYNSYM];
        if (x->nverneed) {
            place(x, VERSYM, ".gnu.version", SHT_GNU_versym, SHF_ALLOC, 2, 2);
            x->sh[VERSYM].sh_link = x->index[DYNSYM];
            place(x, VERNEED, ".gnu.version_r", SHT_GNU_verneed, SHF_ALLOC, 8, 0);
            x->sh[VERNEED].sh_link = x->index[DYNSTR];
            x->sh[VERNEED].sh_info = x->nverneed;
        }
        if (x->nrela) {
            place(x, RELA, ".rela.dyn", SHT_RELA, SHF_ALLOC, 8, sizeof(Elf64_Rela));
            x->sh[RELA].sh_link = x->index[DYNSYM];
        }
    }
    if (!x->rodata_relro)
        input_section(x, SEC_RODATA, ".rodata", SHT_PROGBITS, 0);
    segment(x, PT_LOAD, PF_R, 0, x->pos, x->pos, PAGE);

    size_t rx_start = x->pos = align_up(x->pos, PAGE);
    if (x->data[PLT].len)
        place(x, PLT, ".plt", SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, 8, 8);
    input_section(x, SEC_TEXT, ".text", SHT_PROGBITS, SHF_EXECINSTR);
    if (rx)
        segment(x, PT_LOAD, PF_R | PF_X, rx_start, x->pos - rx_start, x->pos - rx_start, PAGE);

    size_t rw_start = x->pos = rw ? align_up(x->pos, PAGE) : x->pos;
    if (dyn)
        place(x, DYNAMIC, ".dynamic", SHT_DYNAMIC, SHF_ALLOC | SHF_WRITE, 8, sizeof(Elf64_Dyn));
    if (x->data[GOT].len)
        place(x, GOT, ".got", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE, 8, 8);
    /* Foreign objects and -fdata-sections may place const pointers in
       .rodata. Only the loader needs to write to these addresses. */
    if (x->rodata_relro)
        input_section(x, SEC_RODATA, ".data.rel.ro", SHT_PROGBITS, SHF_WRITE);
    input_section(x, SEC_INIT, ".init_array", SHT_INIT_ARRAY, SHF_WRITE);
    input_section(x, SEC_FINI, ".fini_array", SHT_FINI_ARRAY, SHF_WRITE);
    if (dyn && tls) place_tls(x);
    if (dyn) x->pos = align_up(x->pos, PAGE);
    size_t protected_size = x->pos - rw_start;
    input_section(x, SEC_DATA, ".data", SHT_PROGBITS, SHF_WRITE);
    if (!dyn && tls) place_tls(x);
    size_t file_end = x->pos;
    if (!dyn && tls) {
        /* Reserve only virtual storage for the zero-filled TLS tail, control
           block and ordinary BSS. They share the writable PT_LOAD mapping. */
        x->pos = x->sh[SEC_TDATA].sh_offset + x->tls_span;
        x->data[TCB].len = 64;
        place(x, TCB, ".haya.tcb", SHT_NOBITS, SHF_WRITE | SHF_ALLOC, 16, 0);
        x->pos += x->data[TCB].len;
    }
    input_section(x, SEC_BSS, ".bss", SHT_NOBITS, SHF_WRITE);
    x->pos = file_end;
    if (rw) {
        size_t end = x->sh[SEC_BSS].sh_offset + x->sh[SEC_BSS].sh_size;
        segment(x, PT_LOAD, PF_R | PF_W, rw_start, x->pos - rw_start, end - rw_start, PAGE);
    }
    if (tls)
        segment(x, PT_TLS, PF_R, x->sh[SEC_TDATA].sh_offset, x->data[SEC_TDATA].len,
                x->tls_size, x->tls_align);
    if (dyn) {
        x->sh[DYNAMIC].sh_link = x->index[DYNSTR];
        section_segment(x, DYNAMIC, PT_DYNAMIC, PF_R | PF_W);
        segment(x, PT_GNU_RELRO, PF_R, rw_start, protected_size, protected_size, 1);
    }
    segment(x, PT_GNU_STACK, PF_R | PF_W, 0, 0, 0, 16);
    if (x->eh.e_phnum != nph) fatal("internal error: ELF program header count");

    /* Place DWARF after all loadable file bytes, with sh_addr = 0. This
       makes a normal symbol + addend relocation into another debug section
       resolve to its merged section offset, independent of the file layout. */
    if (!x->link->strip) {
        static const char *const names[] = {".debug_info", ".debug_abbrev", ".debug_line"};
        for (int i = SEC_DINFO; i <= SEC_DLINE; i++)
            if (x->data[i].len)
                place(x, i, names[i - SEC_DINFO], SHT_PROGBITS, 0, x->obj->sec[i].align, 0);
    }
}

static uint64_t address(Image *x, Binding *b) {
    if (b->sec == SEC_ABS) return b->offset;
    return x->sh[b->sec].sh_addr + b->offset;
}

static int32_t narrow(uint64_t value, const char *name) {
    if ((int64_t)value > INT32_MAX || (int64_t)value < INT32_MIN)
        fatal("signed 32-bit relocation overflow for '%s'", name);
    return (int32_t)value;
}

static void install_tls_entry(Image *x) {
    unsigned char *code = x->data[SEC_TEXT].data + x->tls_entry;
    uint64_t start = x->sh[SEC_TEXT].sh_addr + x->tls_entry;
    int32_t disp = narrow(x->eh.e_entry - start - sizeof(tls_boot), "TLS startup");
    memcpy(code + 2, &x->sh[TCB].sh_addr, 8);
    memcpy(code + sizeof(tls_boot) - 4, &disp, 4);
    x->eh.e_entry = start;
}

static uint64_t thread_offset(Image *x, Binding *b) {
    return address(x, b) - x->sh[SEC_TDATA].sh_addr - x->tls_span;
}

/* Put the relocation prefix advertised by DT_RELACOUNT first. The
   loader needs only the load bias here, without looking up a symbol. */
static void relative(Image *x, uint64_t slot, uint64_t value) {
    if (x->next_relative >= x->nrelative)
        fatal("internal error: too many relative relocations");
    Elf64_Rela *relas = (Elf64_Rela *)x->data[RELA].data;
    Elf64_Rela *r = &relas[x->next_relative++];
    r->r_offset = slot;
    r->r_info = ELF64_R_INFO(0, R_X86_64_RELATIVE);
    r->r_addend = (int64_t)value;
}

static void apply_relocations(Image *x, unsigned *nrela) {
    for (int sec = 1; sec < SEC_COUNT; sec++) {
        bool debug = dwarf_section(sec);
        if (debug && x->link->strip) continue;
        Vec *refs = &x->obj->sec[sec].relocs;
        Buf *data = &x->data[sec];
        for (int i = 0; i < refs->len; i++) {
            Reloc *r = refs->data[i];
            Binding *b = r->sym->aux;
            if (debug && r->type != REL_64 && r->type != REL_32)
                fatal("unsupported DWARF relocation %d", r->type);
            uint64_t value = address(x, b);
            uint64_t place_addr = x->sh[sec].sh_addr + r->offset;
            bool variable = x->variable_base && !debug;
            if (variable && image_address(b) && (r->type == REL_32 || r->type == REL_32S ||
                                             (r->type == REL_64 && sec == SEC_TEXT)))
                fatal("absolute relocation for '%s' cannot be used in %s", r->sym->name,
                      x->link->shared ? "a shared library, rebuild with -fPIC" : "PIE, rebuild with -fPIE");
            if (variable && !image_address(b) &&
                (r->type == REL_PC32 || r->type == REL_PC64 || (r->type == REL_PLT32 && !b->stub)))
                fatal("PC-relative reference to absolute symbol '%s' in ET_DYN", r->sym->name);
            if (uses_got(r->type)) value = x->sh[GOT].sh_addr + b->slot;
            else if (r->type == REL_PLT32 && b->stub) value = x->sh[PLT].sh_addr + b->stub - 1;
            else if (tls_relocation(r->type)) value = thread_offset(x, b);
            value += (uint64_t)r->addend;
            size_t n = 4;
            switch (r->type) {
            case REL_64:
                n = 8;
                if (!debug && b->loader_pointers) {
                    Elf64_Rela *relas = (Elf64_Rela *)x->data[RELA].data;
                    Elf64_Rela *item = &relas[(*nrela)++];
                    item->r_offset = place_addr;
                    item->r_info = ELF64_R_INFO(b->dynid, R_X86_64_64);
                    item->r_addend = r->addend;
                    value = 0;
                } else if (variable && image_address(b)) {
                    relative(x, place_addr, value);
                }
                break;
            case REL_TPOFF64:
                n = 8;
                break;
            case REL_PC64:
                n = 8;
                value -= place_addr;
                break;
            case REL_PC32: case REL_PLT32:
            case REL_GOTTPOFF:
            case REL_GOTPCREL: case REL_GOTPCRELX: case REL_REX_GOTPCRELX:
                value -= place_addr;
                narrow(value, r->sym->name);
                break;
            case REL_32S: case REL_TPOFF32:
                narrow(value, r->sym->name);
                break;
            case REL_32:
                if (value > UINT32_MAX)
                    fatal("unsigned 32-bit relocation overflow for '%s'", r->sym->name);
                break;
            default:
                fatal("unsupported x86-64 relocation %d for '%s'", r->type, r->sym->name);
            }
            if (nobits(sec) || r->offset > data->len || n > data->len - r->offset)
                fatal("relocation for '%s' outside section", r->sym->name);
            memcpy(data->data + r->offset, &value, n);
        }
    }
}

/* Each indirect binding gets at most one stub: jmp *slot(%rip), then a
   two-byte nop for alignment. No resolver trampoline or lazy binding. */
static void finish_binding(Image *x, Symbol *s, unsigned *nrela) {
    Binding *b = s->aux;
    uint64_t value = address(x, b);
    if (b->got_ref) {
        if (tls_section(b->sec)) value = thread_offset(x, b);
        else if (x->variable_base && image_address(b))
            relative(x, x->sh[GOT].sh_addr + b->slot, value);
        memcpy(x->data[GOT].data + b->slot, &value, 8);
    }
    if (b->stub) {
        unsigned char *p = x->data[PLT].data + b->stub - 1;
        uint64_t stub = x->sh[PLT].sh_addr + b->stub - 1;
        int32_t disp = narrow(x->sh[GOT].sh_addr + b->target - stub - 6, s->name);
        p[0] = 0xff;
        p[1] = 0x25;
        memcpy(p + 2, &disp, 4);
        p[6] = 0x66;
        p[7] = 0x90;
    }
    if (!b->loader_slot && !(b->imported && b->sec == SEC_BSS)) return;
    Elf64_Rela *relas = (Elf64_Rela *)x->data[RELA].data;
    Elf64_Rela *r = &relas[(*nrela)++];
    if (b->imported && b->sec == SEC_BSS) {
        r->r_offset = value;
        r->r_info = ELF64_R_INFO(b->dynid, R_X86_64_COPY);
        return;
    }
    r->r_offset = x->sh[GOT].sh_addr + b->target;
    /* An initial-exec TLS slot contains the offset from the thread
       pointer. The loader assigns it after gathering all startup DSOs. */
    unsigned type = b->kind == SYM_TLS ? R_X86_64_TPOFF64 :
                    b->canonical ? R_X86_64_JUMP_SLOT : R_X86_64_GLOB_DAT;
    r->r_info = ELF64_R_INFO(b->local_tls ? 0 : b->dynid, type);
    if (b->local_tls) r->r_addend = value - x->sh[SEC_TDATA].sh_addr;
}

static void emit_symbols(Image *x) {
    bool full = !x->link->strip;
    unsigned nlocal = 1;
    if (full) {
        byte(&x->data[STRTAB], 0);
        fixed_table(&x->data[SYMTAB], ((size_t)x->obj->symbols.len + 1) * sizeof(Elf64_Sym));
        x->data[SYMTAB].len = sizeof(Elf64_Sym);
    }
    for (int pass = full ? 0 : 1; pass < 2; pass++) {
        for (int i = 0; i < x->obj->symbols.len; i++) {
            Symbol *s = x->obj->symbols.data[i];
            Binding *b = s->aux;
            if ((s->local ? 0 : 1) != pass) continue;
            /* Input section symbols were relocation bases. They carry offsets
               of individual inputs, not new sections in the final image. */
            if (s->local && b->kind == SYM_SECTION) continue;
            if (b->sec == SEC_UNDEF && !b->imported) continue;
            if (dwarf_section(b->sec) && !x->index[b->sec]) continue;
            if (!full && !b->dynid) continue;
            unsigned bind = s->local ? STB_LOCAL : s->weak ? STB_WEAK : STB_GLOBAL;
            Elf64_Sym sym;
            sym.st_info = ELF64_ST_INFO(bind, b->kind);
            sym.st_other = s->visibility;
            sym.st_shndx = b->sec == SEC_ABS ? SHN_ABS : x->index[b->sec];
            sym.st_value = address(x, b);
            if (b->kind == SYM_TLS) sym.st_value -= x->sh[SEC_TDATA].sh_addr;
            sym.st_size = b->size;
            if (b->imported && b->sec != SEC_BSS) {
                sym.st_shndx = SHN_UNDEF;
                if (!b->canonical) sym.st_value = 0;
                sym.st_size = 0;
            }
            if (b->dynid) {
                sym.st_name = b->dynname;
                memcpy(x->data[DYNSYM].data + b->dynid * sizeof(sym), &sym, sizeof(sym));
                if (x->nverneed)
                    ((Elf64_Versym *)x->data[VERSYM].data)[b->dynid] = b->version;
            }
            if (full) {
                sym.st_name = put_string(&x->data[STRTAB], s->name);
                append(&x->data[SYMTAB], &sym, sizeof(sym));
                if (s->local) nlocal++;
            }
        }
    }
    if (full) {
        place(x, STRTAB, ".strtab", SHT_STRTAB, 0, 1, 0);
        place(x, SYMTAB, ".symtab", SHT_SYMTAB, 0, 8, sizeof(Elf64_Sym));
        x->sh[SYMTAB].sh_info = nlocal;
        x->sh[SYMTAB].sh_link = x->index[STRTAB];
    }
}

static void save_image(Image *x, const char *path) {
    place(x, SHSTRTAB, ".shstrtab", SHT_STRTAB, 0, 1, 0);
    x->eh.e_shstrndx = x->index[SHSTRTAB];
    x->eh.e_shoff = align_up(x->pos, 8);
    Buf out;
    fixed_table(&out, x->eh.e_shoff + x->eh.e_shnum * sizeof(Elf64_Shdr));
    memcpy(out.data, &x->eh, sizeof(x->eh));
    memcpy(out.data + x->eh.e_phoff, x->ph, x->eh.e_phnum * sizeof(Elf64_Phdr));
    for (int i = 1; i < NSECS; i++) {
        if (!x->index[i]) continue;
        Elf64_Shdr *h = &x->sh[i];
        memcpy(out.data + x->eh.e_shoff + x->index[i] * sizeof(*h), h, sizeof(*h));
        if (h->sh_type != SHT_NOBITS && h->sh_size)
            memcpy(out.data + h->sh_offset, x->data[i].data, h->sh_size);
    }
    write_file(path, out.data, out.len, true);
}

void write_exe(Link *link, Object *merged, const char *path) {
    Image *x = NEW(Image);
    x->link = link;
    x->obj = merged;
    x->variable_base = link->pie || link->shared;
    x->base = x->variable_base ? 0 : 0x400000;
    x->load_align = PAGE;
    x->bss_align = merged->sec[SEC_BSS].align;
    for (int sec = 1; sec < SEC_COUNT; sec++) {
        size_t align = merged->sec[sec].align;
        if (align > (1u << 30) || (align & (align - 1)))
            fatal("invalid executable section alignment %zu", align);
        if (!dwarf_section(sec)) {
            if (x->variable_base) {
                if (align > x->load_align) x->load_align = align;
            } else if (align > x->base) x->base = align;
        }
        x->data[sec] = merged->sec[sec].buf;
    }
    Symbol *entry = NULL;
    if (!link->shared || link->entry) {
        const char *name = link->entry ? link->entry : "_start";
        entry = map_get(&merged->globals, name);
        if (!entry || entry->sec == SEC_UNDEF || dwarf_section(entry->sec))
            fatal("undefined entry point '%s'", name);
    }

    byte(&x->data[SHSTRTAB], 0);
    if (!link->standalone) {
        byte(&x->data[DYNSTR], 0);
        x->versions = ARRAY(Version *, link->libs.len);
    }
    bind_symbols(x);
    if (!link->standalone) prepare_dynamic(x);
    layout(x);
    if (!link->standalone) dynamic_table(x);
    if (entry) x->eh.e_entry = address(x, entry->aux);
    if (x->tls_align && link->standalone) install_tls_entry(x);
    unsigned nrela = x->nrelative;
    for (int i = 0; i < merged->symbols.len; i++)
        finish_binding(x, merged->symbols.data[i], &nrela);
    apply_relocations(x, &nrela);
    if (nrela != x->nrela || x->next_relative != x->nrelative)
        fatal("internal error: dynamic relocation count");
    emit_symbols(x);
    save_image(x, path);
}
