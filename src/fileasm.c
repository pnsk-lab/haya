#include "parse.h"
#include "x64.h"

/* A small file-scope AT&T assembler for standalone C builds. The first
   pass joins declarations and label names across asm strings. This lets
   forward calls, C declarations and absolute data relocations use the
   very same Symbol, even when a declaration follows its definition. */
typedef struct {
    Var *var;
    Symbol *sym;
    Token *label;
    bool global, local;
} FileSymbol;

typedef struct {
    Object *obj;
    Map names;
    Token *tok;
    int sec;
    CG gen;
    Symbol *active[SEC_COUNT];
    size_t alignment[SEC_COUNT];
} Unit;

static char *space(char *s) {
    return s + strspn(s, " \t\r");
}

static bool same(const char *s, const char *t) {
    return strcmp(s, t) == 0;
}

static void expect_end(Unit *u, char *s) {
    if (*space(s))
        error_tok(u->tok, "unexpected text '%s' in file-scope asm", s);
}

static char *name_end(char *s) {
    while ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
           (*s >= '0' && *s <= '9') || *s == '_' || *s == '.' || *s == '$')
        ++s;
    return s;
}

static FileSymbol *entry(Unit *u, char **cursor) {
    char *s = space(*cursor), *end = name_end(s);
    if (s == end || (*s >= '0' && *s <= '9'))
        error_tok(u->tok, "expected a named symbol in file-scope asm");
    FileSymbol *e = map_getn(&u->names, s, end - s);
    if (!e) {
        e = NEW(FileSymbol);
        e->sym = symbol(u->obj, copystr(s, end - s), false);
        map_set(&u->names, e->sym->name, e);
    }
    *cursor = space(end);
    return e;
}

static uint64_t number(Unit *u, char **cursor) {
    char *s = space(*cursor), *end;
    errno = 0;
    uint64_t n = strtoull(s, &end, 0);
    if (s == end || errno == ERANGE)
        error_tok(u->tok, "invalid integer in file-scope asm");
    *cursor = space(end);
    return n;
}

/* Visibility and symbol types are independent of directive order. */
static void declaration(Unit *u, char *op, char *arg) {
    FileSymbol *e = entry(u, &arg);
    Symbol *s = e->sym;
    if (same(op, ".type")) {
        if (*arg != ',')
            error_tok(u->tok, "expected symbol type after ','");
        arg = space(arg + 1);
        if (*arg == '@' || *arg == '%') arg++;
        int kind = same(arg, "function") ? SYM_FUNC : same(arg, "object") ? SYM_OBJECT : 0;
        if (!kind || (s->kind && kind != s->kind))
            error_tok(u->tok, "invalid assembly type '%s' for '%s'", arg, s->name);
        s->kind = kind;
        return;
    }
    expect_end(u, arg);
    if (same(op, ".hidden") || same(op, ".internal") || same(op, ".protected")) {
        s->visibility = visibility_named(op + 1);
    } else if (same(op, ".local")) {
        e->local = true;
    } else {
        if (same(op, ".weak"))
            s->weak = true;
        e->global = true;
    }
    if ((e->global && (e->local || (e->var && s->local))) || (e->local && s->weak))
        error_tok(u->tok, "conflicting assembly binding for '%s'", s->name);
    if (e->local)
        s->local = true;
}

/* Named sections need a range even when GNU .size was omitted. An
   untyped local jump label moves with its containing function. */
static void finish(Unit *u, int section) {
    Symbol *s = u->active[section];
    if (s)
        s->size = u->obj->sec[section].buf.len - s->value;
    u->active[section] = NULL;
}

static void define(Unit *u, FileSymbol *e) {
    Symbol *s = e->sym;
    if (s->kind == SYM_TLS || (s->kind == SYM_FUNC && u->sec != SEC_TEXT))
        error_tok(u->tok, "invalid assembly section for '%s'", s->name);
    s->local = !e->global && !s->weak;
    s->sec = u->sec;
    s->value = u->obj->sec[u->sec].buf.len;
    if (!s->kind && !s->local)
        s->kind = u->sec == SEC_TEXT ? SYM_FUNC : SYM_OBJECT;
    if (s->kind != SYM_NOTYPE) {
        finish(u, u->sec);
        u->active[u->sec] = s;
        if (s->alignment < u->alignment[u->sec])
            s->alignment = u->alignment[u->sec];
        u->alignment[u->sec] = 0;
    }
    if (e->var)
        e->var->defined = true;
}

static void size(Unit *u, char *arg) {
    FileSymbol *e = entry(u, &arg);
    Symbol *s = e->sym;
    if (*arg != ',' || !e->label || s->sec != u->sec)
        error_tok(u->tok, "invalid .size for '%s'", s->name);
    arg = space(arg + 1);
    size_t extent = u->obj->sec[u->sec].buf.len - s->value;
    if (*arg == '.') {
        arg = space(arg + 1);
        if (*arg++ != '-' || entry(u, &arg)->sym != s)
            error_tok(u->tok, "expected .-%s in .size", s->name);
        s->size = extent;
    } else {
        s->size = number(u, &arg);
        if (s->size > extent)
            error_tok(u->tok, ".size exceeds the definition of '%s'", s->name);
    }
    expect_end(u, arg);
    if (u->active[u->sec] == s)
        u->active[u->sec] = NULL;
}

static void align(Unit *u, char *arg, bool power) {
    uint64_t n = number(u, &arg);
    if (power && n <= 20)
        n = 1u << n;
    else if (power || !n || n > (1u << 20) || (n & (n - 1)))
        error_tok(u->tok, "invalid alignment in file-scope asm");
    expect_end(u, arg);
    size_t old = u->obj->sec[u->sec].buf.len;
    size_t next = section_alloc(u->obj, u->sec, 0, n);
    u->alignment[u->sec] = n;
    if (u->sec == SEC_TEXT && old < next)
        memset(u->gen.code->data + old, 0x90, next - old);
}

static void data(Unit *u, char *arg, int bytes) {
    if (nobits(u->sec))
        error_tok(u->tok, "initialized data in .bss");
    for (;;) {
        Symbol *sym = NULL;
        uint64_t bits = 0;
        if ((*arg >= '0' && *arg <= '9') || *arg == '-' || *arg == '+') {
            bits = number(u, &arg);
        } else {
            if (bytes < 4)
                error_tok(u->tok, "small assembly relocation requires -S");
            sym = entry(u, &arg)->sym;
            if (*arg == '+' || *arg == '-')
                bits = number(u, &arg);
        }
        size_t off = section_alloc(u->obj, u->sec, bytes, 1);
        if (sym)
            relocate(u->obj, u->sec, off, bytes == 8 ? REL_64 : REL_32, sym, (int64_t)bits);
        else
            memcpy(u->obj->sec[u->sec].buf.data + off, &bits, bytes);
        if (*arg != ',') break;
        arg = space(arg + 1);
    }
    expect_end(u, arg);
}

/* File-level branches have named ELF destinations. The instruction
   encoder used by inline asm instead branches within a C function. */
static bool transfer(Unit *u, char *op, char *arg) {
    bool call = same(op, "call") || same(op, "callq");
    if (call || same(op, "jmp") || same(op, "jmpq")) {
        emit(&u->gen, call ? 0xe8 : 0xe9);
    } else if (*op == 'j') {
        int cc = asm_condition(op + 1, strlen(op + 1));
        if (cc < 0) return false;
        emit(&u->gen, 0x0f);
        emit(&u->gen, 0x80 + cc);
    } else {
        return false;
    }
    FileSymbol *e = entry(u, &arg);
    if (!same(arg, "@PLT"))
        expect_end(u, arg);
    Symbol *s = e->sym;
    relocate(u->obj, SEC_TEXT, u->gen.code->len,
             s->local || (e->label && !e->global) ? REL_PC32 : REL_PLT32, s, -4);
    emit32(&u->gen, 0);
    return true;
}

static void line(Unit *u, char *s, bool first) {
    char *end = name_end(s);
    if (s == end)
        error_tok(u->tok, "unsupported file-scope asm '%s' requires -S", s);
    if (*space(end) == ':') {
        FileSymbol *e = entry(u, &s);
        if (first) {
            if (e->label || e->sym->sec || e->sym->alias ||
                (e->var && (e->var->defined || e->var->tentative)))
                error_tok(u->tok, "redefinition of assembly symbol '%s'", e->sym->name);
            e->label = u->tok;
        } else {
            define(u, e);
        }
        s = space(s + 1);
        if (!*s) return;
        end = name_end(s);
    }
    char *op = copystr(s, end - s);
    char *arg = space(end);
    if (same(op, ".globl") || same(op, ".global") || same(op, ".weak") ||
        same(op, ".hidden") || same(op, ".internal") || same(op, ".protected") ||
        same(op, ".local") || same(op, ".type")) {
        if (first)
            declaration(u, op, arg);
        return;
    }
    if (first)
        return;
    if (*op != '.') {
        if (u->sec != SEC_TEXT)
            error_tok(u->tok, "assembly instruction outside .text");
        if (!transfer(u, op, arg))
            native_asm(&u->gen, u->tok, s, 0, NULL, 0);
        return;
    }
    if (same(op, ".section")) {
        op = arg;
        arg += strlen(arg);
    }
    if (same(op, ".text") || same(op, ".rodata") || same(op, ".data") || same(op, ".bss")) {
        expect_end(u, arg);
        u->sec = same(op, ".text") ? SEC_TEXT : same(op, ".data") ? SEC_DATA :
                 same(op, ".rodata") ? SEC_RODATA : SEC_BSS;
    } else if (same(op, ".size")) {
        size(u, arg);
    } else if (same(op, ".p2align") || same(op, ".balign") || same(op, ".align")) {
        align(u, arg, same(op, ".p2align"));
    } else if (same(op, ".zero")) {
        uint64_t bytes = number(u, &arg);
        expect_end(u, arg);
        section_alloc(u->obj, u->sec, bytes, 1);
    } else if (same(op, ".byte") || same(op, ".short") || same(op, ".long") || same(op, ".quad")) {
        data(u, arg, same(op, ".byte") ? 1 : same(op, ".short") ? 2 : same(op, ".long") ? 4 : 8);
    } else {
        error_tok(u->tok, "file-scope assembly directive '%s' requires -S", op);
    }
}

void assemble_file(Parser *p) {
    Unit u = {.obj = p->obj, .sec = SEC_TEXT};
    u.gen.obj = u.obj;
    u.gen.code = &u.obj->sec[SEC_TEXT].buf;
    for (int i = 0; i < p->file_vars.len; i++) {
        Var *v = p->file_vars.data[i];
        FileSymbol *e = NEW(FileSymbol);
        e->var = v;
        e->sym = v->sym;
        map_set(&u.names, e->sym->name, e);
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < p->asm_origins.len; i++) {
            u.tok = p->asm_origins.data[i];
            char *s = u.obj->file_asm.data[i];
            while (*s) {
                size_t len = strcspn(s, "#;\n");
                char *next = s + len;
                while (len && strchr(" \t\r", s[len - 1])) len--;
                char *text = space(copystr(s, len));
                if (*text)
                    line(&u, text, pass == 0);
                if (*next == '#')
                    next += strcspn(next, "\n");
                s = next + (*next != 0);
            }
        }
    }
    for (int section = SEC_TEXT; section <= SEC_BSS; section++)
        finish(&u, section);
    u.obj->file_asm.len = 0;
}
