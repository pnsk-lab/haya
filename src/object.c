#include "object.h"

Object *new_object(const char *path) {
    Object *obj = NEW(Object);
    obj->path = copystr(path, strlen(path));
    for (int i = 0; i < SEC_COUNT; i++)
        obj->sec[i].align = 1;
    obj->sec[SEC_TEXT].align = 16;
    return obj;
}

static Symbol *new_symbol(Object *obj, const char *name, size_t len, bool local) {
    Symbol *s = NEW(Symbol);
    s->name = copystr(name, len);
    s->local = local;
    push(&obj->symbols, s);
    if (!local)
        map_setn(&obj->globals, s->name, len, s);
    return s;
}

Symbol *symbol(Object *obj, const char *name, bool local) {
    size_t len = strlen(name);
    if (!local) {
        Symbol *prev = map_getn(&obj->globals, name, len);
        if (prev)
            return prev;
    }
    return new_symbol(obj, name, len, local);
}

size_t section_alloc(Object *obj, int sec, size_t size, size_t align) {
    if (sec < SEC_TEXT || sec >= SEC_COUNT || !align || align > (1u << 24))
        fatal("invalid section or alignment");
    Section *s = &obj->sec[sec];
    size_t start = align_up(s->buf.len, align);
    if (start > INT32_MAX || size > INT32_MAX - start)
        fatal("%s: section too large for the small code model", obj->path);
    if (s->align < align)
        s->align = align;
    if (nobits(sec))
        s->buf.len = start + size;
    else
        zeros(&s->buf, start + size - s->buf.len);
    return start;
}

void relocate(Object *obj, int sec, size_t off, int type, Symbol *sym, int64_t addend) {
    Reloc *r = NEW(Reloc);
    r->offset = off;
    r->type = type;
    r->sym = sym;
    r->addend = addend;
    if (sym)
        sym->referenced = true;
    push(&obj->sec[sec].relocs, r);
}

/* The ELF writer and linker ignore unused declarations. The assembly
   writer still needs their names when choosing collision-free labels. */
static bool retained(Symbol *s) {
    return opt.assembly || s->sec != SEC_UNDEF || s->referenced || s->alias;
}

/* A compact copy is cheaper than holding every source buffer and syntax
   tree until link time. Used only for multi-source compilation, once per
   translation unit. A fresh C object contains no DSO or linker state. */
Object *retain_object(Object *obj) {
    Object *out = new_object(obj->path);
    /* Globals are already interned. Allocate the final table and vectors
       once so earlier capacities never occupy the retained arena. */
    size_t globals = 0;
    for (int i = 0; i < obj->symbols.len; i++) {
        Symbol *s = obj->symbols.data[i];
        if (!retained(s))
            continue;
        out->symbols.cap++;
        if (!s->local)
            globals++;
    }
    map_reserve(&out->globals, globals);
    if (out->symbols.cap)
        out->symbols.data = ARRAY(void *, out->symbols.cap);
    for (int i = 0; i < obj->symbols.len; i++) {
        Symbol *s = obj->symbols.data[i];
        if (!retained(s))
            continue;
        Symbol *t = new_symbol(out, s->name, strlen(s->name), s->local);
        t->sec = s->sec;
        t->kind = s->kind;
        t->weak = s->weak;
        t->visibility = s->visibility;
        t->readonly = s->readonly;
        t->relro = s->relro;
        t->alignment = s->alignment;
        if (s->section_name) t->section_name = copystr(s->section_name, strlen(s->section_name));
        if (s->alias) t->alias = copystr(s->alias, strlen(s->alias));
        t->referenced = s->referenced;
        t->value = s->value;
        t->size = s->size;
        s->resolved = t;
    }
    for (int i = SEC_TEXT; i < SEC_COUNT; i++) {
        Section *s = &obj->sec[i], *t = &out->sec[i];
        t->align = s->align;
        t->buf.len = s->buf.len;
        if (!nobits(i) && s->buf.len) {
            t->buf.cap = s->buf.len;
            t->buf.data = alloc(t->buf.cap);
            memcpy(t->buf.data, s->buf.data, t->buf.len);
        }
        if (s->relocs.len) {
            t->relocs.cap = s->relocs.len;
            t->relocs.data = ARRAY(void *, t->relocs.cap);
        }
        for (int j = 0; j < s->relocs.len; j++) {
            Reloc *r = s->relocs.data[j];
            relocate(out, i, r->offset, r->type, r->sym->resolved, r->addend);
        }
    }
    for (int i = 0; i < obj->file_asm.len; i++) {
        char *t = obj->file_asm.data[i];
        push(&out->file_asm, copystr(t, strlen(t)));
    }
    for (int i = 0; i < obj->fragments.len; i++) {
        AsmFragment *a = obj->fragments.data[i], *b = NEW(AsmFragment);
        b->offset = a->offset;
        b->text = copystr(a->text, strlen(a->text));
        push(&out->fragments, b);
    }
    return out;
}
