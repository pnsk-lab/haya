#ifndef HAYA_NAMED_H
#define HAYA_NAMED_H

#include "object.h"
#include "elf.h"

/* Per-definition sections are a serialization option. Restrict this pass
   to C definitions; aliases, label symbols and the literal pool must move
   with their owner or keep their shared storage. */
static void auto_sections(Object *obj) {
    if (!opt.function_sections && !opt.data_sections && !opt.kernel && !opt.pic)
        return;
    for (int i = 0; i < obj->symbols.len; i++) {
        Symbol *s = obj->symbols.data[i];
        if (s->section_name || s->alias || !s->name[0] || strchr(s->name, ','))
            continue;
        /* The loader must patch a PIC address table before protecting
           its pages. An ordinary .rodata section would require TEXTREL. */
        if (opt.pic && s->relro) {
            s->section_name = opt.data_sections ?
                format(".data.rel.ro.%s", s->name) : ".data.rel.ro";
            continue;
        }
        /* Kernel images resolve absolute addresses before protecting
           read-only memory. Keep const tables, including callbacks, in
           that mapping even without per-definition sections. */
        if (opt.kernel && !opt.data_sections && s->kind == SYM_OBJECT &&
            s->readonly && (s->sec == SEC_DATA || s->sec == SEC_BSS)) {
            s->section_name = ".rodata";
            continue;
        }
        const char *prefix;
        if (s->kind == SYM_FUNC && s->sec == SEC_TEXT && opt.function_sections) {
            prefix = ".text";
        } else if (opt.data_sections && (s->kind == SYM_OBJECT || s->kind == SYM_TLS)) {
            if (s->sec == SEC_TDATA) prefix = ".tdata";
            else if (s->sec == SEC_TBSS) prefix = ".tbss";
            else if (s->sec != SEC_DATA && s->sec != SEC_BSS) continue;
            else if (s->readonly) prefix = ".rodata";
            else prefix = s->sec == SEC_DATA ? ".data" : ".bss";
        } else {
            continue;
        }
        s->section_name = format("%s.%s", prefix, s->name);
    }
}

/* Share the plain GNU section attribute policy between -c and -S.  An
   extended assembler argument containing a comma is handled separately. */
static bool section_family(const char *name, const char *base) {
    size_t n = strlen(base);
    return !strncmp(name, base, n) && (!name[n] || name[n] == '.');
}

static int named_type(Symbol *s, int *flags) {
    const char *name = s->section_name;
    bool zero = section_family(name, ".bss") || section_family(name, ".sbss") ||
                section_family(name, ".tbss");
    bool ro = (s->readonly && !(opt.pic && s->relro)) || s->sec == SEC_RODATA;
    if (section_family(name, ".rodata") || section_family(name, ".srodata") ||
        section_family(name, ".modinfo") || strstr(name, ".rodata"))
        ro = true;
    if (zero || section_family(name, ".data") || section_family(name, ".sdata") ||
        section_family(name, ".init.data") || section_family(name, ".exit.data"))
        ro = false;
    *flags = ro ? SHF_ALLOC : SHF_ALLOC | SHF_WRITE;
    if (s->kind == SYM_FUNC || section_family(name, ".text") ||
        section_family(name, ".init.text") || section_family(name, ".exit.text"))
        *flags = SHF_ALLOC | SHF_EXECINSTR;
    else if (s->kind == SYM_TLS)
        *flags = SHF_ALLOC | SHF_WRITE | SHF_TLS;
    else if (section_family(name, ".note")) {
        *flags = SHF_ALLOC;
        return SHT_NOTE;
    } else if (section_family(name, ".init_array") || section_family(name, ".fini_array") ||
               section_family(name, ".preinit_array")) {
        *flags = SHF_ALLOC | SHF_WRITE;
        if (section_family(name, ".init_array"))
            return SHT_INIT_ARRAY;
        return section_family(name, ".fini_array") ? SHT_FINI_ARRAY : SHT_PREINIT_ARRAY;
    }
    return zero ? SHT_NOBITS : SHT_PROGBITS;
}

#endif
