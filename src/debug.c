/* DWARF 4, 32-bit section offsets and 64-bit machine addresses. Each
   function gets a complete CU and line program, allowing codegen to
   discard the source locations immediately. The abbreviation table
   and three local section symbols are shared by a translation unit. */
#include "object.h"

static const unsigned char abbreviations[] = {
    1, 0x11, 1,             /* compile_unit, has children */
    0x03, 0x08,             /* name: string */
    0x13, 0x0b,             /* language: data1 */
    0x10, 0x17,             /* stmt_list: sec_offset */
    0x11, 0x01,             /* low_pc: addr */
    0x12, 0x06,             /* high_pc: data4 (range length) */
    0, 0,
    2, 0x2e, 0,             /* subprogram, no children */
    0x03, 0x08,             /* name: string */
    0x3f, 0x0c,             /* external: flag */
    0x3a, 0x0b,             /* decl_file: data1 */
    0x3b, 0x0f,             /* decl_line: udata */
    0x11, 0x01,             /* low_pc: addr */
    0x12, 0x06,             /* high_pc: data4 */
    0, 0,
    0
};

static Symbol *base(Object *obj, int sec, const char *name) {
    Symbol *s = symbol(obj, name, true);
    s->sec = sec;
    s->kind = SYM_SECTION;
    return s;
}

static void uleb(Buf *b, size_t n) {
    while (n >= 128) {
        byte(b, 0x80 | (n & 127));
        n >>= 7;
    }
    byte(b, n);
}

static void sleb(Buf *b, int n) {
    while (n < -64 || n > 63) {
        byte(b, 0x80 | (n & 127));
        n >>= 7;
    }
    byte(b, n & 127);
}

static size_t begin_record(Buf *b) {
    size_t pos = b->len;
    zeros(b, 4);
    return pos;
}

static void end_record(Buf *b, size_t pos) {
    uint32_t len = b->len - pos - 4;
    memcpy(b->data + pos, &len, 4);
}

static const char *filename(Token *tok) {
    return *tok->file->path ? tok->file->path : "<unknown>";
}

static void file_entry(Buf *b, const char *name) {
    append(b, name, strlen(name) + 1);
    zeros(b, 3); /* current directory, unknown timestamp and size */
}

enum { LINE_BASE = -3, LINE_RANGE = 8, OPCODE_BASE = 13 };

static void emit_row(Buf *b, size_t pc, int line) {
    /* A special opcode advances both registers and emits one row. */
    if (line >= LINE_BASE && line < LINE_BASE + LINE_RANGE &&
        pc < (256 - OPCODE_BASE) / LINE_RANGE) {
        byte(b, OPCODE_BASE + pc * LINE_RANGE + (line - LINE_BASE));
        return;
    }
    if (pc) {
        byte(b, 2); /* advance_pc */
        uleb(b, pc);
    }
    if (line) {
        byte(b, 3); /* advance_line */
        sleb(b, line);
    }
    byte(b, 1); /* copy */
}

static void line_program(Object *obj, Symbol *fn, Token *def, Vec *lines) {
    static const unsigned char header[] = {
        1, 1, 1, (unsigned char)LINE_BASE, LINE_RANGE, OPCODE_BASE,
        0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1, /* standard opcode operands */
        0 /* no directory table */
    };
    Buf *b = &obj->sec[SEC_DLINE].buf;
    size_t unit = begin_record(b);
    byte(b, 4);
    byte(b, 0);
    size_t prologue = begin_record(b);
    append(b, header, sizeof(header));
    const char *primary = filename(def);
    file_entry(b, primary);
    Map files = {0};
    int count = 1;
    for (int i = 0; i < lines->len; i++) {
        DebugLine *row = lines->data[i];
        const char *name = filename(row->token);
        if (name != primary && strcmp(name, primary) && !map_get(&files, name)) {
            map_set(&files, name, (void *)(uintptr_t)++count);
            file_entry(b, name);
        }
    }
    byte(b, 0);
    end_record(b, prologue);

    byte(b, 0);
    byte(b, 9);
    byte(b, 2); /* extended set_address */
    relocate(obj, SEC_DLINE, b->len, REL_64, obj->debug_text, fn->value);
    zeros(b, 8);

    int line = 1, file = 1;
    size_t pc = 0;
    DebugLine entry = {0, def};
    for (int i = -1; i < lines->len; i++) {
        DebugLine *row = i < 0 ? &entry : lines->data[i];
        DebugLine *next = i + 1 < lines->len ? lines->data[i + 1] : NULL;
        if (row->offset >= fn->size || (next && next->offset == row->offset))
            continue;
        const char *name = filename(row->token);
        int id = name == primary ? 1 : (int)(uintptr_t)map_get(&files, name);
        if (!id) id = 1;
        if (file != id) {
            byte(b, 4); /* set_file */
            uleb(b, id);
            file = id;
        } else if (row->offset && line == row->token->line) {
            continue;
        }
        emit_row(b, row->offset - pc, row->token->line - line);
        pc = row->offset;
        line = row->token->line;
    }
    byte(b, 2); /* advance_pc to the exclusive end */
    uleb(b, fn->size - pc);
    byte(b, 0);
    byte(b, 1);
    byte(b, 1); /* extended end_sequence */
    end_record(b, unit);
}

static void pc_range(Object *obj, Symbol *fn) {
    Buf *b = &obj->sec[SEC_DINFO].buf;
    relocate(obj, SEC_DINFO, b->len, REL_64, obj->debug_text, fn->value);
    zeros(b, 8);
    uint32_t size = fn->size;
    append(b, &size, 4);
}

void debug_function(Object *obj, Symbol *sym, Token *definition, Vec *lines) {
    if (!obj->debug_text) {
        obj->debug_text = base(obj, SEC_TEXT, ".Ldebug.text");
        obj->debug_line = base(obj, SEC_DLINE, ".Ldebug.line");
        obj->debug_abbrev = base(obj, SEC_DABBREV, ".Ldebug.abbrev");
        append(&obj->sec[SEC_DABBREV].buf, abbreviations, sizeof(abbreviations));
    }
    Buf *b = &obj->sec[SEC_DINFO].buf;
    size_t unit = begin_record(b);
    byte(b, 4);
    byte(b, 0);
    relocate(obj, SEC_DINFO, b->len, REL_32, obj->debug_abbrev, 0);
    zeros(b, 4);
    byte(b, 8); /* address size */
    byte(b, 1); /* compile_unit */
    const char *name = filename(definition);
    append(b, name, strlen(name) + 1);
    byte(b, opt.std && strstr(opt.std, "99") ? 0x0c : 0x1d); /* C99 or C11 */
    relocate(obj, SEC_DINFO, b->len, REL_32, obj->debug_line, obj->sec[SEC_DLINE].buf.len);
    zeros(b, 4);
    pc_range(obj, sym);
    byte(b, 2); /* subprogram */
    append(b, sym->name, strlen(sym->name) + 1);
    byte(b, !sym->local);
    byte(b, 1);
    uleb(b, definition->line);
    pc_range(obj, sym);
    byte(b, 0); /* end of children */
    end_record(b, unit);
    line_program(obj, sym, definition, lines);
}
