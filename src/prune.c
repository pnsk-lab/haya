#include "object.h"

/* Static initializers enter the data sections before we know which inline
   functions will produce code. Keeping all their relocations would import
   unused symbols (and add dynamic relocations to position-independent
   images). Trace the data actually reachable from the emitted program.

   This pass runs on a single, freshly generated translation unit. Each
   allocation in a data section belongs to one symbol. Section-relative
   references and overlapping ELF aliases in arbitrary input files do not
   have that property. */
typedef struct {
    int first, limit;    /* outgoing relocations in this allocation */
    bool dead;           /* cleared on first visit */
} Span;

static int by_value(const void *a, const void *b) {
    const Symbol *x = *(void *const *)a, *y = *(void *const *)b;
    if (x->value != y->value)
        return x->value < y->value ? -1 : 1;
    /* Zero-length objects can share the next object's starting offset. */
    return (x->size > y->size) - (x->size < y->size);
}

static int by_offset(const void *a, const void *b) {
    const Reloc *x = *(void *const *)a, *y = *(void *const *)b;
    return (x->offset > y->offset) - (x->offset < y->offset);
}

static bool ranges(Section *sec, Vec *symbols, Span *span) {
    Vec *refs = &sec->relocs;
    int j = 0;
    size_t end = 0;
    for (int i = 0; i < symbols->len; i++) {
        Symbol *s = symbols->data[i];
        if ((s->kind != SYM_OBJECT && s->kind != SYM_TLS) || s->alias ||
            s->value < end || s->value > sec->buf.len || s->size > sec->buf.len - s->value)
            return false;
        end = s->value + s->size;
        Span *p = &span[s->index];
        p->first = j;
        while (j < refs->len) {
            Reloc *r = refs->data[j];
            if (r->offset >= end) break;
            if (r->offset < s->value || r->type != (ilp32() ? REL_32 : REL_64) ||
                end - r->offset < (ilp32() ? 4u : 8u))
                return false;
            j++;
        }
        p->limit = j;
    }
    return j == refs->len && end == sec->buf.len;
}

/* Relocations only have to be grouped by their containing object. Avoid
   sorting every field of a large designated initializer. Nested compound
   literals can allocate storage before their containing declaration. */
static bool index_data(Section *sec, Vec *symbols, Span *span) {
    if (ranges(sec, symbols, span)) return true;
    if (symbols->len > 1) {
        qsort(symbols->data, symbols->len, sizeof(void *), by_value);
        if (ranges(sec, symbols, span)) return true;
    }
    if (sec->relocs.len < 2) return false;
    qsort(sec->relocs.data, sec->relocs.len, sizeof(void *), by_offset);
    return ranges(sec, symbols, span);
}

struct DataTrace {
    Object *obj;
    Span *span;
    Vec queue;
    int fragments;
};

static int asm_count(Object *obj) {
    /* i386 registers complete functions as file assembly. The x86-64
       emitter only substitutes inline fragments into its binary text. */
    return ilp32() ? obj->file_asm.len : obj->fragments.len;
}

static void visit(DataTrace *t, Symbol *s) {
    if (s->discardable && t->span[s->index].dead) {
        t->span[s->index].dead = false;
        push(&t->queue, s);
    }
}

static void follow(DataTrace *t, Vec *refs, int first, int limit, Vec *callbacks) {
    for (int i = first; i < limit; i++) {
        Reloc *r = refs->data[i];
        Symbol *s = r->sym;
        if (!s) continue;
        if (callbacks && !s->referenced && s->local && s->kind == SYM_FUNC && s->aux && !s->sec)
            push(callbacks, s);
        s->referenced = true;
        visit(t, s);
    }
}

static void drain(DataTrace *t, Vec *callbacks) {
    while (t->queue.len) {
        Symbol *s = t->queue.data[--t->queue.len];
        Span *p = &t->span[s->index];
        follow(t, &t->obj->sec[s->sec].relocs, p->first, p->limit, callbacks);
    }
}

static void compact(int id, Section *sec, Vec *symbols, Span *span) {
    Vec *refs = &sec->relocs;
    int count = 0;
    size_t end = 0;
    bool any = false;
    for (int i = 0; i < symbols->len; i++) {
        Symbol *s = symbols->data[i];
        Span *p = &span[s->index];
        if (p->dead) continue;
        any = true;
        /* Preserve at least the original alignment, including compiler
           templates without a source-level alignment attribute. */
        size_t align = sec->align;
        while (s->value & (align - 1)) align /= 2;
        size_t dest = align_up(end, align);
        if (!nobits(id)) {
            if (dest > end)
                memset(sec->buf.data + end, 0, dest - end);
            if (dest != s->value && s->size)
                memmove(sec->buf.data + dest, sec->buf.data + s->value, s->size);
        }
        for (int j = p->first; j < p->limit; j++) {
            Reloc *r = refs->data[j];
            r->offset -= s->value - dest;
            refs->data[count++] = r;
        }
        s->value = dest;
        end = dest + s->size;
    }
    refs->len = count;
    sec->buf.len = end;
    if (!any) sec->align = 1;
}

static bool eligible(Symbol *s) {
    return s->discardable && s->local && !s->alias &&
        (s->sec == SEC_DATA || s->sec == SEC_RODATA || s->sec == SEC_BSS ||
         s->sec == SEC_TDATA || s->sec == SEC_TBSS);
}

static DataTrace *trace(Object *obj, Vec *sections, bool deferred) {
    bool scan[SEC_COUNT] = {0};
    bool needed = false;
    for (int i = 0; i < obj->symbols.len; i++) {
        Symbol *s = obj->symbols.data[i];
        if (!eligible(s) || (deferred && !obj->sec[s->sec].relocs.len)) continue;
        scan[s->sec] = true;
        /* Without outgoing data references, a referenced object is
           necessarily a root. Skip the graph entirely in that case. */
        if (!s->referenced || obj->sec[s->sec].relocs.len)
            needed = true;
    }
    if (!needed) return NULL;

    Span *span = ARRAY(Span, obj->symbols.len);
    DataTrace *t = NEW(DataTrace);
    t->obj = obj;
    t->span = span;
    t->fragments = asm_count(obj);
    for (int i = 0; i < obj->symbols.len; i++) {
        Symbol *s = obj->symbols.data[i];
        s->index = i;
        if (s->sec < SEC_COUNT && scan[s->sec])
            push(&sections[s->sec], s);
        /* Before code generation only the function liveness changes.
           The inliner still needs the identities of address-taken labels. */
        if (!deferred || s->kind == SYM_FUNC)
            s->referenced = s->alias || s->asm_referenced;
    }
    for (int i = SEC_TEXT; i < SEC_COUNT; i++) {
        Vec *v = &sections[i];
        if (!scan[i]) continue;
        /* Conservatively retain an unfamiliar section and use all its
           outgoing edges as roots, just as we do for text and .init_array. */
        if (!index_data(&obj->sec[i], v, span)) {
            scan[i] = false;
            v->len = 0;
            continue;
        }
        for (int j = 0; j < v->len; j++) {
            Symbol *s = v->data[j];
            if (eligible(s) && !s->asm_referenced)
                span[s->index].dead = true;
            else
                push(&t->queue, s);
        }
    }
    for (int i = SEC_TEXT; i < SEC_COUNT; i++) {
        Vec *v = &obj->sec[i].relocs;
        if (!scan[i])
            follow(t, v, 0, v->len, NULL);
    }
    for (int i = 0; i < obj->retained.len; i++)
        visit(t, obj->retained.data[i]);
    drain(t, NULL);
    return t;
}

/* Delay an address-taken static function if its sole caller could be a
   dead data initializer. Most TUs have no such pointers and need no
   extra trace. A new text reference to a table then releases exactly the
   callbacks reachable through that table, including through data cycles. */
DataTrace *defer_data(Object *obj) {
    Vec sections[SEC_COUNT] = {0};
    static const int ids[] = { SEC_RODATA, SEC_DATA, SEC_TDATA };
    for (size_t i = 0; i < COUNT(ids); i++) {
        Vec *refs = &obj->sec[ids[i]].relocs;
        for (int j = 0; j < refs->len; j++) {
            Reloc *r = refs->data[j];
            Symbol *s = r->sym;
            if (s && s->local && s->kind == SYM_FUNC && s->aux && !s->sec)
                return trace(obj, sections, true);
        }
    }
    return NULL;
}

void data_callbacks(DataTrace *t, Symbol *root, Vec *callbacks) {
    if (root) {
        visit(t, root);
    } else if (t->fragments != asm_count(t->obj)) {
        /* Directly substituted assembler operands have no text relocation. */
        t->fragments = asm_count(t->obj);
        for (int i = 0; i < t->obj->symbols.len; i++) {
            Symbol *s = t->obj->symbols.data[i];
            if (s->asm_referenced) visit(t, s);
        }
    }
    drain(t, callbacks);
}

void prune_data(Object *obj) {
    Vec sections[SEC_COUNT] = {0};
    DataTrace *t = trace(obj, sections, false);
    if (!t) return;
    Span *span = t->span;
    int count = 0;
    for (int i = 0; i < obj->symbols.len; i++)
        if (!span[i].dead)
            obj->symbols.data[count++] = obj->symbols.data[i];
    if (count == obj->symbols.len) return;
    obj->symbols.len = count;
    for (int i = SEC_TEXT; i < SEC_COUNT; i++)
        if (sections[i].len)
            compact(i, &obj->sec[i], &sections[i], span);
}
