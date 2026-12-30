#ifndef HAYA_OBJECT_H
#define HAYA_OBJECT_H

#include "base.h"

/* A translation unit, object file, or a merged set of inputs. ELF relocation
   numbers are also used internally, without a dependency on system headers. */
enum {
    SEC_UNDEF, SEC_TEXT, SEC_RODATA, SEC_DATA, SEC_BSS,
    SEC_INIT, SEC_FINI, SEC_TDATA, SEC_TBSS,
    SEC_DINFO, SEC_DABBREV, SEC_DLINE, SEC_COUNT,
    SEC_ABS = 0xfff1, SEC_COMMON = 0xfff2
};
enum {
    REL_64 = 1, REL_PC32 = 2, REL_PLT32 = 4, REL_GOTPCREL = 9,
    REL_32 = 10, REL_32S = 11, REL_TPOFF64 = 18,
    REL_GOTTPOFF = 22, REL_TPOFF32 = 23, REL_PC64 = 24,
    REL_GOTPCRELX = 41, REL_REX_GOTPCRELX = 42
};
enum { SYM_NOTYPE, SYM_OBJECT, SYM_FUNC, SYM_SECTION, SYM_TLS = 6 };
static inline bool nobits(int sec) { return sec == SEC_BSS || sec == SEC_TBSS; }
typedef struct Symbol Symbol;
typedef struct Reloc Reloc;
typedef struct Section Section;
typedef struct Object Object;

struct Symbol {
    char *name;
    int sec;          /* SEC_UNDEF for pending references */
    int kind;         /* SYM_* */
    bool local;
    bool weak;
    unsigned char visibility; /* VIS_* */
    bool explicit_vis;
    bool referenced;
    bool readonly;
    bool relro;          /* immutable initializer contains addresses */
    bool discardable;    /* anonymous constant or unexported local static */
    bool asm_referenced; /* alias or GNU asm operand, outside relocation graph */
    unsigned char tls_model; /* explicit per-symbol model for code generation */
    bool is_noreturn;    /* declared _Noreturn or __attribute__((noreturn)) */
    unsigned char return_size; /* length of the return instruction, zero if absent */
    bool ms_frame;       /* extra nonvolatile registers in MS x64 functions */
    int index;        /* temp for output symbol number */
    size_t value;     /* section offset; for SEC_COMMON alignment */
    size_t size;
    char *version;    /* DSO export's default version name, or NULL */
    char *section_name; /* GNU section attribute */
    char *alias;        /* target name, if declared as a symbol alias */
    size_t alignment;   /* requested alignment for a named section */
    Symbol *resolved; /* temp for merging */
    void *aux;        /* private to linker */
};
static inline bool symbol_hidden(const Symbol *s) {
    return s->visibility == VIS_HIDDEN || s->visibility == VIS_INTERNAL;
}
struct Reloc {
    size_t offset;    /* section offset of field */
    Symbol *sym;
    int64_t addend;
    int type;         /* REL_* */
};
struct Section {
    Buf buf;          /* for SEC_BSS and SEC_TBSS use len only */
    size_t align;
    Vec relocs;       /* Reloc * */
};
typedef struct {
    size_t offset;   /* .text offset of a one-byte placeholder */
    char *text;      /* fully substituted GNU assembly */
} AsmFragment;
struct Object {
    Section sec[SEC_COUNT];
    int asm_id;       /* template numbers are stable even after dead code removal */
    Vec file_asm;     /* char *, GNU file-scope asm in source order */
    Vec fragments;    /* AsmFragment *, in increasing .text offset order */
    Vec retained;     /* Symbol *, block statics required by emitted code */
    Vec symbols;      /* Symbol * */
    Map globals;      /* by name, non-local only */
    char *path;
    Symbol *debug_text, *debug_abbrev, *debug_line; /* local section bases, codegen only */
};

Object *retain_object(Object *obj);
Object *new_object(const char *path);
Symbol *symbol(Object *obj, const char *name, bool local); /* intern globals; new for locals */
size_t section_alloc(Object *obj, int sec, size_t size, size_t align);
void relocate(Object *obj, int sec, size_t off, int type, Symbol *sym, int64_t addend);
void write_obj(Object *obj, const char *path);
Object *read_obj(const char *path, const unsigned char *data, size_t len);
void write_asm(Object *obj, const char *path);
typedef struct DataTrace DataTrace;
DataTrace *defer_data(Object *obj);
void data_callbacks(DataTrace *t, Symbol *root, Vec *callbacks);
void prune_data(Object *obj);

/* DWARF v4 locations use offsets relative to the final function entry. */
typedef struct {
    size_t offset;
    Token *token;
} DebugLine;
void debug_function(Object *obj, Symbol *sym, Token *definition, Vec *lines);

typedef struct {
    char *name;       /* SONAME or fallback name */
    char *path;
    Map exports;      /* cache of requested Symbol * (kind, size, value, weak) */
    void *impl;       /* private mapped ELF, valid until close_shared */
} Library;
Library *read_shared(const char *path); /* parse ELF .so to retrieve exported symbol metadata */
Symbol *library_symbol(Library *lib, const char *name);
void library_aliases(Library *lib, Symbol *def, Vec *out); /* public data aliases */
void library_imports(Library *lib, Vec *out); /* char * undefined dynamic symbols */
void library_requests(Library *lib, Vec *out); /* strong unversioned imports */
void close_shared(Library *lib);
typedef struct {
    Vec inputs;       /* Object * */
    Vec libs;         /* Library * */
    const char *entry; /* defaults to "_start" */
    const char *interp;
    bool nostart;     /* skip built-in _start */
    bool strip;
    bool standalone;  /* no PT_INTERP, static image */
    bool pie;         /* dynamically loaded ET_DYN executable */
    bool shared;      /* ET_DYN library with no interpreter or startup */
    bool no_undefined, symbolic, symbolic_functions;
    const char *soname;
    bool relocatable; /* -r: retain tentative and unresolved symbols */
    bool export_dynamic;
    const char *runpath;
} Link;
void add_archive(Link *link, const char *path, const unsigned char *data, size_t len, bool whole);
void trim_runtime(Link *link, Object *libc, Object *libm);
Object *merge_objects(Link *link);
void write_exe(Link *link, Object *merged, const char *path);
Object *startup(bool standalone);
void add_wrappers(Object *merged, bool shared);

#endif
