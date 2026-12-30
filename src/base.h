#ifndef HAYA_BASE_H
#define HAYA_BASE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdarg.h>
#include <string.h>
#include <limits.h>
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define NEW(T) ((T *)alloc(sizeof(T)))
#define ARRAY(T,n) ((T *)alloc(sizeof(T) * (size_t)(n)))

/* Zero-filled arenas. A batch keeps shared headers and linked objects
   in the session arena; token streams and syntax trees die with the TU. */
void *alloc(size_t bytes);
void arena_reset(void);
void unit_arena(bool selected);
void release_unit(void);
size_t arena_bytes(void);
char *copystr(const char *p, size_t len);
char *format(const char *fmt, ...);
size_t align_up(size_t n, size_t align);
uint32_t hash_bytes(const char *s, size_t len);

typedef struct {
    unsigned char *data;
    size_t len, cap;
} Buf;
void reserve(Buf *b, size_t extra);
void reserve_stream(Buf *b, size_t extra);
void append(Buf *b, const void *p, size_t n);
void byte(Buf *b, unsigned value);
void zeros(Buf *b, size_t n);
void pad(Buf *b, size_t align);
void prints(Buf *b, const char *fmt, ...);
char *cstr(Buf *b); /* appends a NUL past len */
char *quote_filename(const char *s); /* quoted C or GNU as string */
bool bundled(const char *path, size_t *len); /* built-in header or runtime object */
unsigned char *read_file(const char *path, size_t *size); /* "-" stdin, NULL on failure, 8 trailing NULs */
void write_file(const char *path, const void *p, size_t size, bool executable);

typedef struct { void **data; int len, cap; } Vec;
void push(Vec *v, void *item);

typedef struct Entry Entry;
typedef struct { Entry *slots; size_t len, cap; } Map;
void map_reserve(Map *m, size_t count);
/* Keep the original key bytes alive. map_slot inserts a null value on a
   miss and returns a slot valid until the next insertion or reservation.
   map_set returns the previous value. */
void **map_slot(Map *m, const char *key, size_t n);
void *map_getn(Map *m, const char *key, size_t n);
void *map_setn(Map *m, const char *key, size_t n, void *value);
void *map_get(Map *m, const char *key);
void *map_set(Map *m, const char *key, void *value);

typedef struct Source Source;
struct Source {
    char *path;
    char *text; /* Source buffers have 8 trailing NULs */
    size_t len;
    int line_delta; /* diagnostic display offset, zero by default */
};

typedef struct Token Token;
struct Token {
    const char *text;
    Source *file;
    int len;
    int line; /* 1-based logical __LINE__ */
    unsigned short kind;
    unsigned short flags;
    int end_line; /* physical end, recorded on the last token of each logical line */
};

enum {
    TK_EOF = 0, /* all single-character operators use their ASCII codes */
    TK_ID = 256, TK_NUM, TK_STR, TK_CHAR,
    TK_INC, TK_DEC, TK_ARROW, TK_SHL, TK_SHR, TK_LE, TK_GE, TK_EQ, TK_NE,
    TK_AND, TK_OR, /* && || */
    TK_ADD_EQ, TK_SUB_EQ, TK_MUL_EQ, TK_DIV_EQ, TK_MOD_EQ,
    TK_AND_EQ, TK_OR_EQ, TK_XOR_EQ, TK_SHL_EQ, TK_SHR_EQ,
    TK_ELLIPSIS, TK_PASTE, TK_INVALID, TK_PACK, TK_VISIBILITY
};
enum { BOL = 1, SPACE = 2 }; /* beginning of logical line; whitespace before */

bool equal(Token *t, const char *s); /* compares spelling */
char *spelling(Token *t);
_Noreturn void fatal(const char *fmt, ...);
_Noreturn void error_tok(Token *t, const char *fmt, ...);
void warn_tok(Token *t, const char *fmt, ...);

/* Zero leaves a function's policy at the translation unit default.
   An explicit "keep" attribute overrides a command line thunk option. */
enum { THUNK_DEFAULT, THUNK_KEEP, THUNK_EXTERN, THUNK_INLINE };
/* Symbol visibility values use ELF STV_* numbering. */
enum { VIS_DEFAULT = 0, VIS_INTERNAL = 1, VIS_HIDDEN = 2, VIS_PROTECTED = 3, VIS_INVALID };
static inline unsigned char visibility_named(const char *name) {
    if (!strcmp(name, "default")) return VIS_DEFAULT;
    if (!strcmp(name, "hidden")) return VIS_HIDDEN;
    if (!strcmp(name, "protected")) return VIS_PROTECTED;
    if (!strcmp(name, "internal")) return VIS_INTERNAL;
    return VIS_INVALID;
}

enum { TLS_DEFAULT, TLS_LOCAL_EXEC, TLS_INITIAL_EXEC };
static inline unsigned char tls_model_named(const char *name) {
    if (!strcmp(name, "local-exec")) return TLS_LOCAL_EXEC;
    if (!strcmp(name, "initial-exec")) return TLS_INITIAL_EXEC;
    return TLS_DEFAULT;
}

typedef struct {
    Vec includes;    /* char * dirs for -I, in order */
    Vec sysincludes; /* char * dirs for system headers incl. bundled headers */
    Vec defines;     /* char * strings starting with D or U, e.g. "DNAME=1", "UNAME" */
    Vec forced;      /* char * filenames for -include */
    Vec deps;        /* OUTPUT char * filenames used */
    const char *std; /* c11, c17, gnu11, ... */
    int x86_bits;       /* target instruction mode: 64, 32, or .code16gcc */
    int x86_arch;       /* i386 family baseline: 386 or 686 */
    int regparm;        /* default i386 register argument count */
    int i386_align;     /* minimum function alignment, if requested */
    bool i386_pic;      /* resolve global addresses through the ELF32 GOT */
    bool pic;           /* x86-64 code for interposable shared-library objects */
    unsigned char tls_model; /* default x86-64 TLS addressing model */
    bool stack4;        /* explicit i386 four-byte stack boundary */
    bool stack8;        /* x86 SysV variant with an eight-byte stack */
    bool no_stdinc;
    bool freestanding;
    bool no_red_zone;
    bool frame_pointer;
    bool sibling_calls;
    bool assembly;        /* writing a GNU assembly listing (-S) */
    bool kernel;          /* x86-64 kernel code model */
    unsigned char visibility; /* default visibility of definitions */
    bool relro;           /* keep immutable input in the DSO's read-only area */
    unsigned char indirect_branch, function_return;
    bool indirect_register, indirect_cs;
    bool unwind;          /* emit asynchronous unwind directives in -S */
    bool function_sections, data_sections;
    bool no_simd;
    bool skip_rax;         /* omit vector count in no-SIMD variadic calls */
    bool no_x87_ret;       /* forbid SysV x87 return values */
    bool unsigned_char;
    bool short_wchar;
    bool asm_input;     /* -x assembler-with-cpp */
    bool optimize;
    bool debug;
    bool syntax_only;
    bool werror;
    bool no_pointer_sign;
    unsigned frame_limit; /* first fixed frame size to warn about, zero disables */
    bool quiet;
    Buf *messages;       /* queue translation warnings for ordered output */
    Buf *macro_dump;     /* -dM output, NULL for ordinary preprocessing */
    Map *header_cache;   /* optional immutable lexer results, scoped to one arena */
} Options;
extern Options opt;
static inline bool ilp32(void) {
    return opt.x86_bits == 32 || opt.x86_bits == 16;
}

Token *lex(Source *s, int *count); /* arena array, terminated by TK_EOF, count excludes EOF */
Token *preprocess(const char *path, int *count); /* same convention */
void print_tokens(Buf *out, Token *t);
#endif
