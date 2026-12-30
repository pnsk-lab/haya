#include "object.h"
#include "named.h"

_Static_assert(sizeof(Elf64_Ehdr) == 64 && sizeof(Elf64_Shdr) == 64 &&
               sizeof(Elf64_Sym) == 24 && sizeof(Elf64_Rela) == 24,
               "ELF64 record layout mismatch");

static const char *const section_names[] = {
    "", ".text", ".rodata", ".data", ".bss", ".init_array", ".fini_array",
    ".tdata", ".tbss", ".debug_info", ".debug_abbrev", ".debug_line"
};
_Static_assert(COUNT(section_names) == SEC_COUNT, "missing ELF section name");

static bool debug_section(int sec) {
    return sec == SEC_DINFO || sec == SEC_DABBREV || sec == SEC_DLINE;
}

static bool tls_section(int sec) {
    return sec == SEC_TDATA || sec == SEC_TBSS;
}

/* TLS definitions contain offsets in the per-thread image. Undefined and
   tentative TLS symbols keep STT_TLS until the final link assigns a section. */
static void check_tls_symbol(const char *path, const char *name, int sec, int kind) {
    if (sec != SEC_UNDEF && sec != SEC_COMMON && kind != SYM_SECTION &&
        tls_section(sec) != (kind == SYM_TLS))
        fatal("%s: inconsistent TLS section for symbol '%s'", path, name);
}

static void check_tls_reloc(const char *path, unsigned type, Symbol *sym) {
    bool tls = type == REL_GOTTPOFF || type == REL_TPOFF32 || type == REL_TPOFF64;
    /* A section-relative reference such as .tdata@TPOFF has STT_SECTION. */
    if (tls != (sym->kind == SYM_TLS || tls_section(sym->sec)))
        fatal("%s: TLS relocation mismatch for symbol '%s'", path, sym->name);
}

/* Plan all file offsets first. The second pass writes directly into a single
   allocation, even for a large translation unit with thousands of symbols. */
typedef struct {
    Elf64_Shdr *sh;
    int n;
    Buf names;
    size_t offset;
} Layout;

static int add_section(Layout *l, const char *name, int type, int flags,
                       size_t size, size_t align, size_t entsize) {
    if (l->n + 1 >= SHN_LORESERVE)
        fatal("too many ELF sections in object");
    int index = l->n++;
    Elf64_Shdr *s = &l->sh[index];
    s->sh_name = l->names.len;
    append(&l->names, name, strlen(name) + 1);
    s->sh_type = type;
    s->sh_flags = flags;
    s->sh_entsize = entsize;
    s->sh_addralign = align ? align : 1;
    /* .bss and .tbss constrain memory alignment but occupy no file bytes. */
    s->sh_offset = type == SHT_NOBITS ? l->offset : align_up(l->offset, s->sh_addralign);
    s->sh_size = size;
    if (type != SHT_NOBITS)
        l->offset = s->sh_offset + size;
    return index;
}

static bool emit_symbol(Symbol *s) {
    return s->sec != SEC_UNDEF || s->referenced;
}

static bool slot_reference(int type) {
    return type == REL_GOTPCREL || type == REL_GOTPCRELX ||
           type == REL_REX_GOTPCRELX || type == REL_GOTTPOFF;
}

/* GNU ld -r assumes that all STT_SECTION symbols denote section offset
   zero. A merged input's slice offset normally goes into the addend.
   GOT relocations instead address a slot, so preserve the identity of a
   nonzero slice used that way with its own local symbol. */
static int reserve_aliases(Vec *relocs, int next) {
    for (int i = 0; i < relocs->len; i++) {
        Reloc *r = relocs->data[i];
        Symbol *s = r->sym;
        if (!s || s->kind != SYM_SECTION || !s->value || s->index)
            continue;
        if (slot_reference(r->type))
            s->index = next++;
    }
    return next;
}

/* The parser uses one section of each storage class. Only an object that
   actually defines named symbols needs a second placement pass. Keep
   Symbol and Reloc in their original coordinate system so the usual
   writer and the linker still have a canonical input. */
typedef struct {
    const char *name;
    Section *data;
    int type, flags;
    size_t entsize;
    bool needed;
    int index, rela, base; /* ELF section, relocation table, STT_SECTION */
} Output;

typedef struct {
    Symbol *sym;
    Output *output;
    size_t offset;
} Placement;

typedef struct {
    Output *sections;
    int count;
    Placement *positions;  /* indexed by original symbol ordinal */
    Vec ranges[SEC_COUNT]; /* nonoverlapping allocations in original order */
} Partition;

static bool array_section(int type) {
    return type == SHT_INIT_ARRAY || type == SHT_FINI_ARRAY || type == SHT_PREINIT_ARRAY;
}

static void standard_section(Output *out, Object *obj, int i) {
    out->name = section_names[i];
    out->data = &obj->sec[i];
    out->type = nobits(i) ? SHT_NOBITS : SHT_PROGBITS;
    out->flags = SHF_ALLOC;
    if (debug_section(i))
        out->flags = 0;
    else if (i == SEC_TEXT)
        out->flags |= SHF_EXECINSTR;
    else if (i != SEC_RODATA)
        out->flags |= SHF_WRITE;
    if (tls_section(i))
        out->flags |= SHF_TLS;
    if (i == SEC_INIT || i == SEC_FINI) {
        out->type = i == SEC_INIT ? SHT_INIT_ARRAY : SHT_FINI_ARRAY;
        out->entsize = 8;
    }
}

static Output *named_section(Partition *p, Map *names, Symbol *s) {
    const char *name = s->section_name;
    if (strchr(name, ','))
        fatal("section '%s' uses assembler-specific arguments, use -S", name);
    if (!strcmp(name, ".symtab") || !strcmp(name, ".strtab") ||
        !strcmp(name, ".shstrtab") || !strcmp(name, ".note.GNU-stack") ||
        section_family(name, ".eh_frame") || !strncmp(name, ".debug_", 7) ||
        !strncmp(name, ".rela", 5))
        fatal("reserved ELF section name '%s'", name);
    int flags;
    int type = named_type(s, &flags);
    if ((s->kind == SYM_TLS) != !!(flags & SHF_TLS) ||
        (s->kind == SYM_FUNC && type != SHT_PROGBITS) ||
        (section_family(name, ".tbss") && s->kind != SYM_TLS) ||
        (section_family(name, ".tdata") && s->kind != SYM_TLS))
        fatal("invalid section '%s' for symbol '%s'", name, s->name);
    if (array_section(type) && s->size % 8)
        fatal("invalid array section '%s'", name);
    Output *out = map_get(names, name);
    if (!out) {
        out = &p->sections[p->count++];
        out->name = name;
        out->data = NEW(Section);
        out->type = type;
        out->flags = flags;
        out->entsize = array_section(type) ? 8 : 0;
        map_set(names, name, out);
    } else if (out->type != type || out->flags != flags) {
        fatal("section type conflict for '%s' in '%s'", s->name, name);
    }
    out->needed = true;
    return out;
}

static int original_order(const void *a, const void *b) {
    Symbol *x = (*(Placement *const *)a)->sym;
    Symbol *y = (*(Placement *const *)b)->sym;
    if (x->value != y->value)
        return x->value < y->value ? -1 : 1;
    /* Empty objects can be allocated at the start of the next one. */
    return (x->size > y->size) - (x->size < y->size);
}

/* Locate the allocation containing a label, relocation or DWARF address. */
static Placement *containing(Partition *p, int sec, size_t pos) {
    Vec *ranges = &p->ranges[sec];
    int lo = 0, hi = ranges->len;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        Placement *at = ranges->data[mid];
        if (at->sym->value <= pos)
            lo = mid + 1;
        else
            hi = mid;
    }
    Placement *at = lo ? ranges->data[lo - 1] : NULL;
    if (!at || pos - at->sym->value >= at->sym->size)
        fatal("unmapped address %s+%zu in named section layout", section_names[sec], pos);
    return at;
}

static void place_definition(Placement *at, Section *src) {
    Symbol *s = at->sym;
    Section *dst = at->output->data;
    size_t align = s->alignment;
    if (s->kind == SYM_FUNC && align < 16) align = 16;
    if (!align) {
        align = src->align;
        while (align > 1 && (s->value & (align - 1))) align /= 2;
    }
    if (align > dst->align) dst->align = align;
    at->offset = align_up(dst->buf.len, align);
    if (at->offset > INT32_MAX || s->size > INT32_MAX - at->offset)
        fatal("section '%s' too large for the small code model", at->output->name);
    bool zero = nobits(s->sec);
    if (at->output->type == SHT_NOBITS) {
        if (!zero)
            for (size_t i = 0; i < s->size; i++)
                if (src->buf.data[s->value + i])
                    fatal("nonzero initializer for '%s' in a NOBITS section", s->name);
        dst->buf.len = at->offset + s->size;
    } else {
        zeros(&dst->buf, at->offset - dst->buf.len);
        if (zero)
            zeros(&dst->buf, s->size);
        else if (s->size)
            append(&dst->buf, src->buf.data + s->value, s->size);
    }
}

static void partition_sections(Partition *p, Object *obj, int named, int *local) {
    Output *parts = ARRAY(Output, SEC_COUNT + (size_t)named);
    memcpy(parts, p->sections, sizeof(Output) * SEC_COUNT);
    p->sections = parts;
    p->positions = ARRAY(Placement, obj->symbols.len);
    Map names = {0}, symbols = {0};
    bool split[SEC_COUNT] = {false};
    for (int i = 1; i < SEC_COUNT; i++)
        map_set(&names, parts[i].name, &parts[i]);
    for (int i = 0; i < obj->symbols.len; i++) {
        Symbol *s = obj->symbols.data[i];
        if (s->section_name && s->sec > 0 && s->sec < SEC_COUNT && !s->alias)
            split[s->sec] = true;
    }
    for (int i = 1; i < SEC_COUNT; i++) {
        /* A named object can also target an ordinary section. For instance,
           int n __attribute__((section(".data"))) starts in SEC_BSS. */
        parts[i].data = NEW(Section);
        if (!split[i])
            *parts[i].data = obj->sec[i];
    }
    for (int i = 0; i < obj->symbols.len; i++) {
        Symbol *s = obj->symbols.data[i];
        if (s->sec <= 0 || s->sec >= SEC_COUNT || !split[s->sec] || s->kind == SYM_SECTION)
            continue;
        Placement *at = &p->positions[i];
        at->sym = s;
        map_set(&symbols, s->name, at);
        if (s->alias || s->kind == SYM_NOTYPE)
            continue;
        at->output = s->section_name ? named_section(p, &names, s) : &parts[s->sec];
        if (parts[s->sec].base && !at->output->base)
            at->output->base = (*local)++;
        push(&p->ranges[s->sec], at);
    }

    for (int i = 1; i < SEC_COUNT; i++) {
        if (!split[i]) continue;
        Section *src = &obj->sec[i];
        Vec *v = &p->ranges[i];
        if (v->len > 1)
            qsort(v->data, v->len, sizeof(void *), original_order);
        size_t end = 0;
        for (int j = 0; j < v->len; j++) {
            Placement *at = v->data[j];
            Symbol *s = at->sym;
            if (s->value < end || s->value > src->buf.len || s->size > src->buf.len - s->value)
                fatal("invalid allocation of '%s' in %s", s->name, section_names[i]);
            place_definition(at, src);
            end = s->value + s->size;
        }
        for (int j = 0; j < src->relocs.len; j++) {
            Reloc *ref = src->relocs.data[j];
            Placement *at = containing(p, i, ref->offset);
            if (at->output->type == SHT_NOBITS)
                fatal("relocation for '%s' in a NOBITS section", at->sym->name);
            Reloc *moved = NEW(Reloc);
            *moved = *ref;
            moved->offset = at->offset + (ref->offset - at->sym->value);
            push(&at->output->data->relocs, moved);
        }
    }

    /* An alias names the same allocation. A computed goto label resides
       inside a function; it must travel with that function's bytes. */
    for (int i = 0; i < obj->symbols.len; i++) {
        Placement *at = &p->positions[i];
        if (!at->sym || at->output) continue;
        Placement *target = at;
        for (int j = 0; target->sym->alias; j++) {
            target = map_get(&symbols, target->sym->alias);
            if (!target || j >= obj->symbols.len)
                fatal("invalid named section alias '%s'", at->sym->name);
        }
        if (!target->output)
            target = containing(p, at->sym->sec, at->sym->value);
        at->output = target->output;
        at->offset = target->offset + (at->sym->value - target->sym->value);
    }
}

void write_obj(Object *obj, const char *path) {
    auto_sections(obj);
    Layout l = {0};
    l.n = 1;                   /* null section */
    l.offset = sizeof(Elf64_Ehdr);
    byte(&l.names, 0);

    size_t strsize = 1;
    int local = 1, nlocal = 0, nglobal = 0;  /* symbol zero is reserved */
    Output standard[SEC_COUNT] = {0};
    Partition p = { .sections = standard, .count = SEC_COUNT };
    bool slices = false;
    int named = 0;
    for (int i = 0; i < obj->symbols.len; i++) {
        Symbol *s = obj->symbols.data[i];
        s->index = 0;
        if (!emit_symbol(s))
            continue;
        if (s->sec == SEC_UNDEF && s->local)
            fatal("%s: undefined local symbol '%s'", obj->path, s->name);
        check_tls_symbol(obj->path, s->name, s->sec, s->kind);
        if (s->sec < SEC_COUNT) {
            standard[s->sec].needed = true;
            if (s->section_name && s->sec && !s->alias)
                named++;
        }
        if (s->kind == SYM_SECTION) {
            if (!s->local || s->sec <= SEC_UNDEF || s->sec >= SEC_COUNT)
                fatal("%s: invalid section symbol", obj->path);
            if (!standard[s->sec].base)
                standard[s->sec].base = local++;
            if (s->value)
                slices = true;
            continue;
        }
        if (s->local)
            nlocal++;
        else
            nglobal++;
        if (s->name[0])
            strsize += strlen(s->name) + 1;
    }
    if (strsize > UINT32_MAX)
        fatal("%s: object string table too large", obj->path);

    for (int i = 1; i < SEC_COUNT; i++)
        standard_section(&standard[i], obj, i);
    if (named)
        partition_sections(&p, obj, named, &local);

    Elf64_Shdr small[2 * SEC_COUNT + 4] = {0};
    l.sh = p.count == SEC_COUNT ? small : ARRAY(Elf64_Shdr, 2 * (size_t)p.count + 4);
    for (int i = 1; i < p.count; i++) {
        Output *o = &p.sections[i];
        if (i >= SEC_INIT && !o->data->buf.len && !o->needed)
            continue;
        o->index = add_section(&l, o->name, o->type, o->flags,
                               o->data->buf.len, o->data->align, o->entsize);
    }
    for (int i = 1; i < p.count; i++) {
        Output *o = &p.sections[i];
        Vec *refs = &o->data->relocs;
        if (!refs->len)
            continue;
        if (slices)
            local = reserve_aliases(refs, local);
        o->rela = add_section(&l, format(".rela%s", o->name), SHT_RELA, SHF_INFO_LINK,
                              sizeof(Elf64_Rela) * refs->len, 8, sizeof(Elf64_Rela));
        l.sh[o->rela].sh_info = o->index;
    }

    nlocal += local;
    add_section(&l, ".note.GNU-stack", SHT_PROGBITS, 0, 0, 1, 0);
    int sym = add_section(&l, ".symtab", SHT_SYMTAB, 0,
                          sizeof(Elf64_Sym) * (nlocal + nglobal), 8, sizeof(Elf64_Sym));
    int str = add_section(&l, ".strtab", SHT_STRTAB, 0, strsize, 1, 0);
    l.sh[sym].sh_link = str;
    l.sh[sym].sh_info = nlocal;
    int names = add_section(&l, ".shstrtab", SHT_STRTAB, 0, 0, 1, 0);
    l.sh[names].sh_size = l.names.len;
    size_t shoff = align_up(l.offset + l.names.len, 8);
    size_t size = shoff + sizeof(Elf64_Shdr) * l.n;
    unsigned char *out = alloc(size);

    Elf64_Ehdr *h = (void *)out;
    memcpy(h->e_ident, ELFMAG, SELFMAG);
    h->e_ident[EI_CLASS] = ELFCLASS64;
    h->e_ident[EI_DATA] = ELFDATA2LSB;
    h->e_ident[EI_VERSION] = EV_CURRENT;
    h->e_type = ET_REL;
    h->e_machine = EM_X86_64;
    h->e_version = EV_CURRENT;
    h->e_ehsize = sizeof(*h);
    h->e_shoff = shoff;
    h->e_shentsize = sizeof(Elf64_Shdr);
    h->e_shnum = l.n;
    h->e_shstrndx = names;

    Elf64_Sym *syms = (void *)(out + l.sh[sym].sh_offset);
    unsigned char *strings = out + l.sh[str].sh_offset;
    size_t pos = 1;
    int global = nlocal;
    for (int i = 1; i < p.count; i++) {
        Output *o = &p.sections[i];
        if (o->base) {
            syms[o->base].st_info = ELF64_ST_INFO(STB_LOCAL, STT_SECTION);
            syms[o->base].st_shndx = o->index;
        }
    }
    for (int i = 0; i < obj->symbols.len; i++) {
        Symbol *s = obj->symbols.data[i];
        if (!emit_symbol(s))
            continue;
        if (s->kind == SYM_SECTION) {
            if (s->index) {
                Elf64_Sym *alias = &syms[s->index];
                alias->st_info = ELF64_ST_INFO(STB_LOCAL, tls_section(s->sec) ? STT_TLS : STT_NOTYPE);
                alias->st_shndx = p.sections[s->sec].index;
                alias->st_value = s->value;
            } else {
                s->index = p.sections[s->sec].base;
            }
            continue;
        }
        s->index = s->local ? local++ : global++;
        Elf64_Sym *e = &syms[s->index];
        int bind = s->local ? STB_LOCAL : s->weak ? STB_WEAK : STB_GLOBAL;
        e->st_info = ELF64_ST_INFO(bind, s->kind);
        e->st_other = s->visibility;
        if (named && p.positions[i].output) {
            e->st_shndx = p.positions[i].output->index;
            e->st_value = p.positions[i].offset;
        } else {
            e->st_shndx = s->sec < SEC_COUNT ? p.sections[s->sec].index : s->sec;
            e->st_value = s->value;
        }
        e->st_size = s->size;
        if (s->name[0]) {
            e->st_name = pos;
            size_t len = strlen(s->name) + 1;
            memcpy(strings + pos, s->name, len);
            pos += len;
        }
    }

    for (int i = 1; i < p.count; i++) {
        Output *o = &p.sections[i];
        Section *s = o->data;
        if (o->type != SHT_NOBITS && s->buf.len)
            memcpy(out + l.sh[o->index].sh_offset, s->buf.data, s->buf.len);
        if (!o->rela)
            continue;
        l.sh[o->rela].sh_link = sym;
        Elf64_Rela *entries = (void *)(out + l.sh[o->rela].sh_offset);
        for (int j = 0; j < s->relocs.len; j++) {
            Reloc *r = s->relocs.data[j];
            if (!r->sym || !r->sym->index)
                fatal("%s: missing relocation symbol in %s", obj->path, o->name);
            check_tls_reloc(obj->path, r->type, r->sym);
            int target = r->sym->index;
            int64_t addend = r->addend;
            if (r->sym->kind == SYM_SECTION && !slot_reference(r->type)) {
                int sec = r->sym->sec;
                target = p.sections[sec].base;
                addend += (uint64_t)r->sym->value;
                /* DWARF describes PCs as .text + function offset. Move
                   each such reference with its function, retaining a
                   local STT_SECTION base even for a weak function. */
                if (named && p.ranges[sec].len) {
                    Placement *at = containing(&p, sec, (size_t)addend);
                    target = at->output->base;
                    addend = at->offset + ((size_t)addend - at->sym->value);
                }
            }
            entries[j].r_offset = r->offset;
            entries[j].r_info = ELF64_R_INFO(target, r->type);
            entries[j].r_addend = addend;
        }
    }
    memcpy(out + l.sh[names].sh_offset, l.names.data, l.names.len);
    memcpy(out + shoff, l.sh, sizeof(Elf64_Shdr) * l.n);
    write_file(path, out, size, false);
}

/* A section in the input may occupy just a slice of an output section.
   Relocations and symbols are checked against that slice before rebasing. */
typedef struct {
    int sec;
    size_t base;
} Slice;

typedef struct {
    const char *path;
    const unsigned char *data;
    Object *obj;
    Elf64_Shdr *sh;
    Slice *slices;
    size_t nsec, nsym;
    int symtab, xindex;
    Symbol **syms;
} Input;

static bool in_range(size_t limit, size_t offset, size_t size) {
    return offset <= limit && size <= limit - offset;
}

static const char *string_table(Input *in, size_t i) {
    if (!i || i >= in->nsec || in->sh[i].sh_type != SHT_STRTAB || !in->sh[i].sh_size)
        fatal("%s: invalid ELF string table", in->path);
    const char *str = (const char *)in->data + in->sh[i].sh_offset;
    if (str[0] || str[in->sh[i].sh_size - 1])
        fatal("%s: unterminated ELF string table", in->path);
    return str;
}

static int classify(Input *in, Elf64_Shdr *s, const char *name) {
    if (!(s->sh_flags & SHF_ALLOC) || s->sh_type == SHT_NOTE ||
        !strcmp(name, ".eh_frame") || !strncmp(name, ".eh_frame.", 10))
        return SEC_UNDEF;
    if ((s->sh_flags & SHF_COMPRESSED) ||
        ((s->sh_flags & SHF_EXECINSTR) && (s->sh_flags & (SHF_WRITE | SHF_TLS))))
        fatal("%s: unsupported ELF section flags for '%s'", in->path, name);
    if (s->sh_flags & SHF_TLS) {
        if (s->sh_type == SHT_NOBITS)
            return SEC_TBSS;
        if (s->sh_type == SHT_PROGBITS)
            return SEC_TDATA;
        fatal("%s: unsupported TLS section type %u for '%s'", in->path, s->sh_type, name);
    }
    if (s->sh_type == SHT_NOBITS)
        return SEC_BSS;
    if (s->sh_type == SHT_INIT_ARRAY || s->sh_type == SHT_FINI_ARRAY) {
        if (s->sh_size % 8)
            fatal("%s: invalid array section '%s'", in->path, name);
        return s->sh_type == SHT_INIT_ARRAY ? SEC_INIT : SEC_FINI;
    }
    if (s->sh_type != SHT_PROGBITS)
        fatal("%s: unsupported ELF section type %u for '%s'", in->path, s->sh_type, name);
    if (s->sh_flags & SHF_EXECINSTR)
        return SEC_TEXT;
    if (opt.relro && section_family(name, ".data.rel.ro"))
        return SEC_RODATA;
    return s->sh_flags & SHF_WRITE ? SEC_DATA : SEC_RODATA;
}

static void read_sections(Input *in, size_t nstr) {
    const char *names = nstr ? string_table(in, nstr) : "";
    size_t debug[SEC_COUNT] = {0};
    bool supported = true;
    for (size_t i = 1; i < in->nsec; i++) {
        Elf64_Shdr *s = &in->sh[i];
        if (s->sh_type == SHT_SYMTAB) {
            if (in->symtab)
                fatal("%s: multiple ELF symbol tables", in->path);
            in->symtab = i;
        }
        if (s->sh_type == SHT_SYMTAB_SHNDX)
            in->xindex = i;
        if (s->sh_name && (!nstr || s->sh_name >= in->sh[nstr].sh_size))
            fatal("%s: invalid ELF section name", in->path);
        const char *name = names + s->sh_name;
        /* Keep only self-contained DWARF. External compilers can place
           strings and ranges in additional sections we do not load. */
        if (!(s->sh_flags & SHF_ALLOC) && !strncmp(name, ".debug_", 7)) {
            int id = SEC_DINFO;
            while (id <= SEC_DLINE && strcmp(name, section_names[id]))
                id++;
            if (id > SEC_DLINE || debug[id] || s->sh_type != SHT_PROGBITS || s->sh_flags)
                supported = false;
            else
                debug[id] = i;
            continue;
        }
        int sec = classify(in, s, name);
        if (!sec)
            continue;
        size_t align = s->sh_addralign ? s->sh_addralign : 1;
        if ((align & (align - 1)) || align > (1u << 24))
            fatal("%s: invalid alignment of section '%s'", in->path, name);
        if (sec == SEC_INIT || sec == SEC_FINI)
            align = 8; /* no padding between consecutive function pointers */
        Section *dst = &in->obj->sec[sec];
        size_t base = align_up(dst->buf.len, align);
        if (!in_range(INT32_MAX, base, s->sh_size))
            fatal("%s: section too large for the small code model", in->path);
        dst->buf.len = base + s->sh_size;
        if (dst->align < align)
            dst->align = align;
        in->slices[i].sec = sec;
        in->slices[i].base = base;
    }
    if (supported && debug[SEC_DINFO] && debug[SEC_DABBREV] && debug[SEC_DLINE]) {
        for (int sec = SEC_DINFO; sec <= SEC_DLINE; sec++) {
            size_t i = debug[sec];
            in->slices[i].sec = sec;
            in->obj->sec[sec].buf.len = in->sh[i].sh_size;
        }
    }
    /* Split sections can arrive in the thousands with -ffunction-sections.
       Size each output buffer once and copy each byte only once. */
    for (int sec = 1; sec < SEC_COUNT; sec++) {
        Buf *buf = &in->obj->sec[sec].buf;
        if (!nobits(sec) && buf->len) {
            buf->data = alloc(buf->len);
            buf->cap = buf->len;
        }
    }
    for (size_t i = 1; i < in->nsec; i++) {
        Slice *dst = &in->slices[i];
        Elf64_Shdr *s = &in->sh[i];
        if (dst->sec && !nobits(dst->sec) && s->sh_size)
            memcpy(in->obj->sec[dst->sec].buf.data + dst->base,
                   in->data + s->sh_offset, s->sh_size);
    }
}

static void read_symbols(Input *in) {
    Elf64_Shdr *tab = &in->sh[in->symtab];
    if (tab->sh_entsize != sizeof(Elf64_Sym) || tab->sh_size % sizeof(Elf64_Sym) ||
        !tab->sh_size || tab->sh_size / sizeof(Elf64_Sym) > INT_MAX)
        fatal("%s: invalid ELF symbol table", in->path);
    in->nsym = tab->sh_size / sizeof(Elf64_Sym);
    in->syms = ARRAY(Symbol *, in->nsym);
    const char *names = string_table(in, tab->sh_link);
    size_t strsize = in->sh[tab->sh_link].sh_size;
    const unsigned char *xindex = NULL;
    if (in->xindex) {
        Elf64_Shdr *x = &in->sh[in->xindex];
        if (x->sh_link != (unsigned)in->symtab || x->sh_size != in->nsym * sizeof(Elf64_Word))
            fatal("%s: invalid ELF symbol index table", in->path);
        xindex = in->data + x->sh_offset;
    }
    for (size_t i = 1; i < in->nsym; i++) {
        Elf64_Sym e;
        memcpy(&e, in->data + tab->sh_offset + sizeof(e) * i, sizeof(e));
        if (e.st_name >= strsize)
            fatal("%s: invalid ELF symbol name", in->path);
        const char *name = names + e.st_name;
        int bind = ELF64_ST_BIND(e.st_info);
        int kind = ELF64_ST_TYPE(e.st_info);
        if (kind == STT_FILE)
            continue;
        Elf64_Word ndx = e.st_shndx;
        int sec;
        if (ndx == SHN_UNDEF || ndx == SHN_ABS || ndx == SHN_COMMON) {
            sec = ndx;
            if (sec == SEC_COMMON && (e.st_size > INT32_MAX || e.st_value > (1u << 24) ||
                                      (e.st_value & (e.st_value - 1))))
                fatal("%s: invalid common symbol '%s'", in->path, name);
        } else {
            if (ndx == SHN_XINDEX && xindex)
                memcpy(&ndx, xindex + sizeof(ndx) * i, sizeof(ndx));
            else if (ndx >= SHN_LORESERVE)
                fatal("%s: unsupported ELF section index for '%s'", in->path, name);
            if (ndx == 0 || ndx >= in->nsec)
                fatal("%s: invalid ELF section index for '%s'", in->path, name);
            sec = in->slices[ndx].sec;
            if (!sec)
                continue; /* e.g. symbols local to debug sections */
            if (!in_range(in->sh[ndx].sh_size, e.st_value, e.st_size))
                fatal("%s: symbol '%s' outside section", in->path, name);
            e.st_value += in->slices[ndx].base;
            if (kind == STT_SECTION)
                name = section_names[sec];
        }
        if (kind == STT_COMMON)
            kind = SYM_OBJECT;
        if ((kind > STT_SECTION && kind != STT_TLS) ||
            (bind > STB_WEAK && bind != STB_GNU_UNIQUE))
            fatal("%s: unsupported ELF symbol '%s'", in->path, name);
        check_tls_symbol(in->path, name, sec, kind);
        if (bind != STB_LOCAL && (!*name || map_get(&in->obj->globals, name)))
            fatal("%s: invalid or duplicate global symbol '%s'", in->path, name);
        Symbol *s = symbol(in->obj, name, bind == STB_LOCAL);
        s->kind = kind;
        s->sec = sec;
        s->value = e.st_value;
        s->size = e.st_size;
        s->weak = bind == STB_WEAK || bind == STB_GNU_UNIQUE;
        s->visibility = ELF64_ST_VISIBILITY(e.st_other);
        in->syms[i] = s;
    }
}

static int relocation_size(Input *in, unsigned type) {
    switch (type) {
    case REL_64: case REL_PC64: case REL_TPOFF64:
        return 8;
    case REL_PC32: case REL_PLT32: case REL_32: case REL_32S:
    case REL_TPOFF32: case REL_GOTTPOFF:
    case REL_GOTPCREL: case REL_GOTPCRELX: case REL_REX_GOTPCRELX:
        return 4;
    case 16: case 17:                  /* DTPMOD64, DTPOFF64 */
    case 19: case 20: case 21:         /* TLSGD, TLSLD, DTPOFF32 */
    case 34: case 35: case 36:         /* TLSDESC family */
        fatal("%s: unsupported dynamic TLS relocation %u, use local-exec or initial-exec",
              in->path, type);
    default:
        fatal("%s: unsupported x86-64 relocation %u", in->path, type);
    }
}

static void read_relocations(Input *in, Elf64_Shdr *s) {
    if (!s->sh_info || s->sh_info >= in->nsec)
        fatal("%s: invalid ELF relocation target", in->path);
    Slice *dst = &in->slices[s->sh_info];
    if (!dst->sec)
        return; /* relocations against discarded sections */
    if (s->sh_type != SHT_RELA || s->sh_link != (unsigned)in->symtab || !in->symtab ||
        s->sh_entsize != sizeof(Elf64_Rela) || s->sh_size % sizeof(Elf64_Rela) ||
        nobits(dst->sec))
        fatal("%s: invalid or unsupported ELF relocation table", in->path);
    size_t size = in->sh[s->sh_info].sh_size;
    for (size_t off = 0; off < s->sh_size; off += sizeof(Elf64_Rela)) {
        Elf64_Rela r;
        memcpy(&r, in->data + s->sh_offset + off, sizeof(r));
        unsigned type = ELF64_R_TYPE(r.r_info);
        if (type == R_X86_64_NONE)
            continue;
        unsigned index = ELF64_R_SYM(r.r_info);
        if (!in_range(size, r.r_offset, relocation_size(in, type)))
            fatal("%s: relocation outside section", in->path);
        if (!index && !in->syms[0]) {
            in->syms[0] = symbol(in->obj, ".Lzero", true);
            in->syms[0]->sec = SEC_ABS;
        }
        if (index >= in->nsym || !in->syms[index])
            fatal("%s: invalid ELF relocation symbol %u", in->path, index);
        check_tls_reloc(in->path, type, in->syms[index]);
        relocate(in->obj, dst->sec, dst->base + r.r_offset, type, in->syms[index], r.r_addend);
    }
}

Object *read_obj(const char *path, const unsigned char *data, size_t len) {
    /* Archive members may begin on a two-byte boundary. Use memcpy to read
       records rather than treating the file as aligned C structures. */
    Elf64_Ehdr h;
    if (len < sizeof(h))
        fatal("%s: truncated ELF header", path);
    memcpy(&h, data, sizeof(h));
    if (memcmp(h.e_ident, ELFMAG, SELFMAG) || h.e_ident[EI_CLASS] != ELFCLASS64 ||
        h.e_ident[EI_DATA] != ELFDATA2LSB || h.e_ident[EI_VERSION] != EV_CURRENT ||
        h.e_version != EV_CURRENT || h.e_type != ET_REL || h.e_machine != EM_X86_64)
        fatal("%s: expected a relocatable x86-64 ELF object", path);
    if (h.e_ehsize != sizeof(h) || h.e_shentsize != sizeof(Elf64_Shdr) ||
        !h.e_shoff || !in_range(len, h.e_shoff, sizeof(Elf64_Shdr)))
        fatal("%s: invalid ELF section header table", path);

    Elf64_Shdr zero;
    memcpy(&zero, data + h.e_shoff, sizeof(zero));
    size_t count = h.e_shnum ? h.e_shnum : zero.sh_size;
    size_t names = h.e_shstrndx == SHN_XINDEX ? zero.sh_link : h.e_shstrndx;
    if (zero.sh_type != SHT_NULL || !count || count > INT_MAX ||
        count > (len - h.e_shoff) / sizeof(Elf64_Shdr))
        fatal("%s: invalid ELF section count", path);

    Input in = {0};
    in.path = path;
    in.data = data;
    in.obj = new_object(path);
    in.nsec = count;
    in.sh = ARRAY(Elf64_Shdr, count);
    in.slices = ARRAY(Slice, count);
    memcpy(in.sh, data + h.e_shoff, count * sizeof(Elf64_Shdr));
    size_t remaining = len;
    for (size_t i = 1; i < count; i++) {
        Elf64_Shdr *s = &in.sh[i];
        if (s->sh_type == SHT_NOBITS)
            continue;
        if (!in_range(len, s->sh_offset, s->sh_size) || s->sh_size > remaining)
            fatal("%s: ELF section %zu outside file", path, i);
        remaining -= s->sh_size;
    }
    read_sections(&in, names);
    if (in.symtab)
        read_symbols(&in);
    for (size_t i = 1; i < count; i++) {
        Elf64_Shdr *s = &in.sh[i];
        if (s->sh_type == SHT_RELA || s->sh_type == SHT_REL)
            read_relocations(&in, s);
    }
    return in.obj;
}
