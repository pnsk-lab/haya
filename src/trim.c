#include "object.h"

/* Haya's bundled runtime objects have one contiguous text section. Each
   function starts on a 16-byte boundary, internal branches stay inside the
   symbol and every cross-function reference has a relocation. This contract
   does not apply to arbitrary input objects. */
typedef struct Unit Unit;
typedef struct {
    Unit *unit;
    Symbol *symbol;
    int first, limit;         /* slice of .text relocations */
    bool live;
} Function;

struct Unit {
    Object *obj;
    Function **at;            /* by original text offset / 16 */
    size_t slots;
};

typedef struct {
    Unit units[2];
    Vec queue;
} Graph;

/* Validate both objects completely before changing either of them. Unknown
   code, overlapping functions, aliases or an unfamiliar relocation layout
   simply disable trimming for this link. */
static bool index_unit(Unit *u) {
    Object *o = u->obj;
    Section *text = &o->sec[SEC_TEXT];
    size_t len = text->buf.len;
    if (!len || text->align != 16) return false;
    u->slots = (len + 15) / 16;
    u->at = ARRAY(Function *, u->slots);

    int count = 0;
    for (int i = 0; i < o->symbols.len; i++) {
        Symbol *s = o->symbols.data[i];
        if (s->sec != SEC_TEXT) continue;
        if (s->kind != SYM_FUNC || !s->size || (s->value & 15) ||
            s->value >= len || s->size > len - s->value || u->at[s->value / 16])
            return false;
        Function *f = NEW(Function);
        f->unit = u;
        f->symbol = s;
        u->at[s->value / 16] = f;
        count++;
    }

    int r = 0;
    for (size_t pos = 0; pos < len;) {
        Function *f = u->at[pos / 16];
        if (!f) return false;
        count--;
        size_t end = pos + f->symbol->size;
        f->first = r;
        while (r < text->relocs.len) {
            Reloc *ref = text->relocs.data[r];
            if (ref->offset >= end) break;
            if (ref->offset < pos || end - ref->offset < 4) return false;
            if (ref->type == REL_TPOFF32) {
                if (ref->addend) return false;
            } else if (ref->addend != -4 || (ref->type != REL_PLT32 &&
                       ref->type != REL_PC32 && ref->type != REL_REX_GOTPCRELX)) {
                return false;
            }
            r++;
        }
        f->limit = r;
        pos = align_up(end, 16);
        for (size_t i = end; i < pos && i < len; i++)
            if (text->buf.data[i]) return false;
    }
    return !count && r == text->relocs.len;
}

static void mark(Graph *g, Unit *u, Symbol *s) {
    if (!s || s->sec != SEC_TEXT) return;
    Function *f = u->at[s->value / 16];
    if (!f->live) {
        f->live = true;
        push(&g->queue, f);
    }
}

static void root(Graph *g, const char *name) {
    for (int i = 0; i < 2; i++) {
        Unit *u = &g->units[i];
        if (u->obj) mark(g, u, map_get(&u->obj->globals, name));
    }
}

static void follow(Graph *g, Unit *u, Symbol *s) {
    if (s->sec == SEC_UNDEF) root(g, s->name);
    else mark(g, u, s);
}

static void compact(Unit *u) {
    Object *o = u->obj;
    Section *text = &o->sec[SEC_TEXT];
    Vec *refs = &text->relocs;
    size_t end = 0;
    int n = 0;
    for (size_t i = 0; i < u->slots; i++) {
        Function *f = u->at[i];
        if (!f) continue;
        Symbol *s = f->symbol;
        if (!f->live) {
            s->sec = SEC_UNDEF; /* removed with stale imports below */
            continue;
        }

        /* Walking in address order guarantees that a destination never
           overlaps a later function or its relocation records. */
        size_t dest = align_up(end, 16);
        memset(text->buf.data + end, 0, dest - end);
        if (dest != s->value)
            memmove(text->buf.data + dest, text->buf.data + s->value, s->size);
        for (int j = f->first; j < f->limit; j++) {
            Reloc *r = refs->data[j];
            r->offset -= s->value - dest;
            refs->data[n++] = r;
        }
        s->value = dest;
        end = dest + s->size;
    }
    refs->len = n;
    text->buf.len = end;

    /* A reference from discarded code no longer makes an import necessary. */
    for (int i = 0; i < o->symbols.len; i++) {
        Symbol *s = o->symbols.data[i];
        s->referenced = false;
    }
    for (int i = SEC_TEXT; i < SEC_COUNT; i++) {
        Vec *v = &o->sec[i].relocs;
        for (int j = 0; j < v->len; j++) {
            Reloc *r = v->data[j];
            r->sym->referenced = true;
        }
    }
    Map globals = {0};
    int count = 0;
    for (int i = 0; i < o->symbols.len; i++) {
        Symbol *s = o->symbols.data[i];
        if (!s->sec && !s->referenced) continue;
        o->symbols.data[count++] = s;
        if (!s->local) map_set(&globals, s->name, s);
    }
    o->symbols.len = count;
    o->globals = globals;
}

void trim_runtime(Link *link, Object *libc, Object *libm) {
    if (link->relocatable || link->export_dynamic || link->libs.len || libc == libm)
        return;
    Graph g = {0};
    g.units[0].obj = libc;
    g.units[1].obj = libm;
    for (int i = 0; i < 2; i++) {
        Unit *u = &g.units[i];
        if (u->obj && !index_unit(u)) return;
    }

    /* Keep both sides of any conflicting definitions. Regular link-time
       precedence and diagnostics still apply to user overrides and weak
       functions. All external references count, including address-taking. */
    root(&g, link->entry ? link->entry : "_start");
    for (int i = 0; i < link->inputs.len; i++) {
        Object *o = link->inputs.data[i];
        if (o == libc || o == libm) continue;
        for (int j = 0; j < o->symbols.len; j++) {
            Symbol *s = o->symbols.data[j];
            if (!s->local && (s->sec || s->referenced)) root(&g, s->name);
        }
    }
    for (int i = 0; i < 2; i++) {
        Unit *u = &g.units[i];
        Object *o = u->obj;
        if (!o) continue;
        if (o == libc && libm) {
            for (int j = 0; j < o->symbols.len; j++) {
                Symbol *s = o->symbols.data[j];
                if (s->local || !s->sec) continue;
                Symbol *other = map_get(&libm->globals, s->name);
                if (other && other->sec) root(&g, s->name);
            }
        }
        /* Data, including constructor tables, always survives. */
        for (int j = SEC_RODATA; j < SEC_COUNT; j++) {
            Vec *refs = &o->sec[j].relocs;
            for (int k = 0; k < refs->len; k++) {
                Reloc *r = refs->data[k];
                if (r->sym->kind == SYM_FUNC && (r->type != REL_64 || r->addend))
                    return;
                follow(&g, u, r->sym);
            }
        }
    }
    for (int i = 0; i < g.queue.len; i++) {
        Function *f = g.queue.data[i];
        Vec *refs = &f->unit->obj->sec[SEC_TEXT].relocs;
        for (int j = f->first; j < f->limit; j++) {
            Reloc *r = refs->data[j];
            follow(&g, f->unit, r->sym);
        }
    }
    for (int i = 0; i < 2; i++)
        if (g.units[i].obj) compact(&g.units[i]);
}
