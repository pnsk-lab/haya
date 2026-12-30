#include "x64.h"

/* A span ends at each local branch or non-returning instruction. Any
   suffix of a span may be reached by a label. Keeping just the earliest
   reachable byte is enough: there are no transfers inside that suffix.
   The native encoder already knows the boundaries, so neither decoding
   nor a per-byte reachability map is needed. */
typedef struct {
    int end, first, target, out, dest;
    int8_t cc;                 /* LOCAL_* or x86 condition */
    uint8_t length, keep;      /* original and relaxed branch sizes */
} Span;

typedef struct {
    Span *spans;
    int count, begin;
    int *work;
    int pending;
} Graph;

void flow_edge(CG *g, size_t begin, int cc) {
    if (g->code->len > INT_MAX)
        fatal("code section exceeds 2 GiB");
    Span s = {0};
    s.cc = cc;
    s.end = s.first = (int)g->code->len;
    if (cc == LOCAL_ASM)
        s.dest = g->asm_targets.len - 1;
    s.length = s.keep = g->code->len - begin;
    append(&g->edges, &s, sizeof(s));
}

void stop_flow(CG *g) {
    if (track_flow() && !stopped(g))
        flow_edge(g, g->code->len, LOCAL_STOP);
    g->stopped = g->code->len + 1;
}

static int containing(Graph *m, int pos) {
    int low = 0, high = m->count;
    while (low < high) {
        int mid = low + (high - low) / 2;
        if (pos < m->spans[mid].end)
            high = mid;
        else
            low = mid + 1;
    }
    return low;
}

static int enter_at(Graph *m, int i, int pos) {
    if (pos < m->begin || i == m->count)
        fatal("internal error: branch outside function");
    Span *s = &m->spans[i];
    if (s->first == s->end)
        m->work[m->pending++] = i;
    if (s->first > pos)
        s->first = pos;
    return i;
}

static int enter(Graph *m, int pos) {
    return enter_at(m, containing(m, pos), pos);
}

static void reachable(CG *g, Graph *m) {
    enter_at(m, 0, m->begin);
    /* Computed goto targets can escape to a static initializer.
       asm goto targets are reachable via a live template only. */
    for (int i = 0; i < g->code_labels.len; i++) {
        Label *label = g->code_labels.data[i];
        if (label->sym && !label->asm_only)
            enter(m, (int)(label_jump(label)->offset - 1));
    }
    while (m->pending) {
        int i = m->work[--m->pending];
        Span *s = &m->spans[i];
        if (s->cc == LOCAL_STOP)
            continue;
        /* A zero-length STOP at this offset (e.g. after an asm that
           cannot fall through) also blocks the implicit next edge. */
        if (s->cc != LOCAL_JUMP && i + 1 < m->count && m->spans[i + 1].end > s->end)
            enter_at(m, i + 1, s->end);
        if (s->cc == LOCAL_ASM) {
            Jump **targets = g->asm_targets.data[s->dest];
            for (; *targets; targets++)
                enter(m, (int)((*targets)->offset - 1));
            continue;
        }
        unsigned char *end = g->code->data + s->end;
        int32_t delta;
        if (s->length == 2)
            delta = (int8_t)end[-1];
        else
            memcpy(&delta, end - 4, 4);
        s->target = s->end + delta;
        s->dest = enter(m, s->target);
    }
}

/* Return -1 for a byte in deleted code. Other addresses are relative
   to the start of the original section until the prologue is trimmed. */
static int address(Graph *m, int pos) {
    int i = containing(m, pos);
    if (i == m->count)
        return -1;
    Span *s = &m->spans[i];
    return pos < s->first ? -1 : s->out + (pos - s->first);
}

static int layout(Graph *m) {
    int pos = m->begin;
    for (int i = 0; i < m->count; i++) {
        Span *s = &m->spans[i];
        if (s->first != s->end) {
            s->out = pos;
            pos += s->end - s->length - s->first + s->keep;
        }
    }
    return pos;
}

/* A branch's destination span stays fixed as its output position moves. */
static int destination(Graph *m, Span *s) {
    Span *t = &m->spans[s->dest];
    return t->out + (s->target - t->first);
}

static int relax(Graph *m) {
    /* Every deletion shortens distances. Bound the number of iterations
       to prevent chains of branches inducing quadratic compile time. */
    for (int pass = 0; pass < 3; pass++) {
        int end = layout(m);
        bool changed = false;
        for (int i = 0; i < m->count; i++) {
            Span *s = &m->spans[i];
            if (s->first == s->end || !s->keep || s->cc == LOCAL_CALL)
                continue;
            int next = s->out + (s->end - s->first - s->length) + s->keep;
            int d = destination(m, s) - next;
            if (!d) {
                s->keep = 0;
                changed = true;
            } else if (s->keep > 2 && d <= 127 && d + s->keep - 2 >= -128) {
                s->keep = 2;
                changed = true;
            }
        }
        if (!changed)
            return end;
    }
    return layout(m);
}

static void rewrite(CG *g, Graph *m) {
    unsigned char *code = g->code->data;
    for (int i = 0; i < m->count; i++) {
        Span *s = &m->spans[i];
        if (s->first == s->end)
            continue;
        int body = s->end - s->first - s->length;
        if (s->out != s->first && body)
            memmove(code + s->out, code + s->first, body);
        if (!s->keep)
            continue;
        unsigned char *p = code + s->out + body;
        int32_t d = destination(m, s) - (s->out + body + s->keep);
        if (s->keep == 2) {
            if (d != (int8_t)d)
                fatal("internal error: short branch overflow");
            p[0] = s->cc < 0 ? 0xeb : 0x70 + s->cc;
            p[1] = (unsigned char)d;
        } else {
            if (s->cc < 0) {
                *p++ = s->cc == LOCAL_CALL ? 0xe8 : 0xe9;
            } else {
                *p++ = 0x0f;
                *p++ = 0x80 + s->cc;
            }
            memcpy(p, &d, 4);
        }
    }
}

static void remap(CG *g, Graph *m, int first_reloc, int first_asm) {
    Vec *refs = &g->obj->sec[SEC_TEXT].relocs;
    int kept = first_reloc;
    for (int i = first_reloc; i < refs->len; i++) {
        Reloc *r = refs->data[i];
        int pos = address(m, (int)r->offset);
        if (pos >= 0) {
            r->offset = pos;
            refs->data[kept++] = r;
        }
    }
    refs->len = kept;
    Vec *frags = &g->obj->fragments;
    kept = first_asm;
    for (int i = first_asm; i < frags->len; i++) {
        AsmFragment *f = frags->data[i];
        int pos = address(m, (int)f->offset);
        if (pos >= 0) {
            f->offset = pos;
            frags->data[kept++] = f;
        }
    }
    frags->len = kept;
    for (int i = 0; i < g->code_labels.len; i++) {
        Label *label = g->code_labels.data[i];
        if (label->sym) {
            Jump *j = label_jump(label);
            j->offset = address(m, (int)(j->offset - 1)) + 1;
            if (!j->offset && label->asm_only) {
                label->sym->referenced = label->sym->asm_referenced = false;
                label->sym = NULL;
            }
        }
    }
    kept = 0;
    for (int i = 0; i < g->lines.len; i++) {
        DebugLine *row = g->lines.data[i];
        int pos = address(m, m->begin + (int)row->offset);
        if (pos >= 0) {
            row->offset = pos - m->begin;
            g->lines.data[kept++] = row;
        }
    }
    g->lines.len = kept;
}

void compact_flow(CG *g, int first_reloc, int first_asm) {
    Symbol *fn = g->fn->var->sym;
    Span *last = (Span *)(g->edges.data + g->edges.len) - 1;
    if ((size_t)last->end < g->code->len)
        flow_edge(g, g->code->len, LOCAL_STOP);
    Graph m = {0};
    m.spans = (Span *)g->edges.data;
    m.count = g->edges.len / sizeof(Span);
    m.begin = (int)fn->value;
    m.work = ARRAY(int, m.count);
    reachable(g, &m);
    int end = opt.optimize ? relax(&m) : layout(&m);
    if ((size_t)end == g->code->len)
        return;
    last = m.spans + m.count - 1;
    if (last->first == last->end)
        fn->return_size = 0;
    remap(g, &m, first_reloc, first_asm);
    rewrite(g, &m);
    g->code->len = end;
}
