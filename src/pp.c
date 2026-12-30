#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "pp.h"
#include "literals.h"

#include <sys/stat.h>
#include <time.h>

/* Input files and replacement lists are immutable arrays of lexer tokens.
   Only tokens participating in an expansion need extra state. An expansion
   works on a short pending list in front of the as-yet unread input, so a
   function-like macro can also consume parentheses supplied by its caller. */
typedef struct Macro Macro;
typedef struct Hide Hide;
typedef struct Item Item;
typedef struct Block Block;
typedef struct Pack Pack;
typedef struct Saved Saved;
typedef struct Group Group;
typedef struct Frame Frame;

enum { DIRECT_ARGS = 8 };

struct Macro {
    bool function, variadic, direct;
    int special;
    Token *params;
    int arity;                /* includes the variadic parameter, if any */
    Token *body;
    int n;
    int *param;               /* parameter index + 1 for each replacement token */
};

enum {
    ORDINARY, LINE, FILE_NAME, BASE_FILE, BASENAME, LEVEL, DATE, TIME, COUNTER,
    HAS_INCLUDE, HAS_NEXT, HAS_BUILTIN, HAS_ATTRIBUTE, HAS_FEATURE, PRAGMA
};

struct Hide {
    Macro *macro;
    Hide *next;
};

struct Item {
    Token tok;
    Hide *hide;
    Item *next;
};

typedef struct {
    Item *head, *last;
    int trailing;
} List;

typedef struct {
    Token *raw, *end;
    Item *pending;
    int gap;
    bool source;              /* only file input can resume across directives */
} Input;

typedef struct {
    Item *raw;
    Item *expanded;
    bool ready, omitted;
    int trailing;
} Arg;

typedef struct {
    Source *src;
    Token *tokens, *guard;
    int count;
    char *identity;
    uint64_t dev, ino;
    int64_t bytes, seconds, nanoseconds;
    bool cacheable, strict, assembly, shared;
} File;

struct Frame {
    Frame *parent;
    File *file;
    Source *logical;
    Token *next;
    Group *group;
    int search_index, level;
};

struct Saved {
    Macro *macro;
    Saved *prev;
};

struct Pack {
    int value;
    Token *name;
    Pack *prev;
};

struct Block {
    Block *next;
    size_t used, size;
};

typedef struct {
    Map macros;
    Map saved;
    Vec names;                    /* collected only for -dM */
    uint32_t lengths[256];        /* possible lengths per leading byte, modulo 32 */
    unsigned char possible[8192]; /* possible middle bytes, modulo eight per bucket */
    Map files, once;
    Frame *frame;
    char *base, *date, *time;
    unsigned counter;
    Pack *pack_stack;
    int pack;
    int depth;
    Block *pool, *block;
    Buf output;
    Token eof;
} PP;

static void expand(PP *p, Input *in, Buf *flat, List *out, bool condition);
static void enter_file(PP *p, File *file, int search, int level);
static bool next_run(PP *p, Input *in);
static File *find_header(PP *p, const char *name, bool quoted, bool next, int *index);
static char *header_name(Token *at, Token *t, int n, bool *quoted);
static Token *pragma(PP *p, Token *t, Token *end);
static bool needs_space(Token *a, Token *b);

/* The scratch pool is reused whenever the pending expansion list empties.
   Spellings and lexer tokens themselves live in the translation unit arena. */
static void *temp(PP *p, size_t bytes) {
    size_t n = (bytes + 7) & ~(size_t)7;
    Block *b = p->block;
    if (!b || b->size - b->used < n) {
        if (b && b->next && b->next->size >= n) {
            b = b->next;
            b->used = 0;
        } else {
            size_t size = n > 16384 ? n : 16384;
            Block *new_block = alloc(sizeof(Block) + size);
            new_block->size = size;
            if (b) {
                new_block->next = b->next;
                b->next = new_block;
            } else {
                p->pool = new_block;
            }
            b = new_block;
        }
        p->block = b;
    }
    void *ptr = (char *)(b + 1) + b->used;
    b->used += n;
    return ptr;
}

static void reset_temp(PP *p) {
    if (p->pool) {
        p->block = p->pool;
        p->block->used = 0;
    }
}

static bool same(Token *a, Token *b) {
    return a->len == b->len && !memcmp(a->text, b->text, a->len);
}

/* Conservative filters only. A stale bit after #undef is harmless. */
#define LENGTH_BIT(t) (1u << ((t)->len & 31))
#define MIDDLE_BIT(t) (1u << ((unsigned char)(t)->text[(t)->len >> 1] & 7))
#define MAYBE_MACRO(p, t) ((p)->lengths[(unsigned char)(t)->text[0]] & LENGTH_BIT(t))

static unsigned filter(Token *t) {
    const unsigned char *s = (const unsigned char *)t->text;
    return (s[0] * 103u + s[t->len - 1] * 19u + t->len * 37u) & 8191u;
}

static Macro *lookup(PP *p, Token *t) {
    if (t->kind != TK_ID || !(p->possible[filter(t)] & MIDDLE_BIT(t)))
        return NULL;
    return map_getn(&p->macros, t->text, t->len);
}

static Macro *install(PP *p, Token *name, Macro *m) {
    p->lengths[(unsigned char)name->text[0]] |= LENGTH_BIT(name);
    p->possible[filter(name)] |= MIDDLE_BIT(name);
    Macro *old = map_setn(&p->macros, name->text, name->len, m);
    if (opt.macro_dump && m && !m->special)
        push(&p->names, spelling(name));
    return old;
}

static Token *generated(const char *path, const char *src, size_t n, int *count) {
    Source *s = NEW(Source);
    s->path = (char *)path;
    s->len = n;
    s->text = alloc(n + 8);
    memcpy(s->text, src, n);
    return lex(s, count);
}

static void replace(Token *tok, int kind, const char *s) {
    tok->kind = kind;
    tok->text = s;
    tok->len = (int)strlen(s);
}

static void check_extra(Token *t, Token *end) {
    if (t < end)
        warn_tok(t, "extra tokens at end of preprocessing directive");
}

static bool equivalent(Macro *a, Macro *b) {
    if (a->special != b->special || a->function != b->function ||
        a->arity != b->arity || a->variadic != b->variadic || a->n != b->n)
        return false;
    for (int i = 0; i < a->arity; i++)
        if (!same(a->params + i, b->params + i))
            return false;
    for (int i = 0; i < a->n; i++) {
        if (!same(a->body + i, b->body + i))
            return false;
        if (i && ((a->body[i].flags ^ b->body[i].flags) & SPACE))
            return false;
    }
    return true;
}

static void define_macro(PP *p, Token *at, Token *t, Token *end) {
    if (t == end || t->kind != TK_ID)
        error_tok(at, "expected an identifier after #define");
    Token *name = t++;
    if (equal(name, "defined"))
        error_tok(name, "'defined' cannot be used as a macro name");
    Macro *m = NEW(Macro);
    if (t < end && t->kind == '(' && !(t->flags & SPACE)) {
        m->function = true;
        t++;
        if (t < end && t->kind != ')') {
            Buf params = {0};
            for (;;) {
                if (t == end || (t->kind != TK_ID && t->kind != TK_ELLIPSIS))
                    error_tok(t == end ? name : t, "expected macro parameter");
                Token param = *t++;
                if (param.kind == TK_ELLIPSIS) {
                    replace(&param, TK_ID, "__VA_ARGS__");
                    m->variadic = true;
                } else if (t < end && t->kind == TK_ELLIPSIS) {
                    /* GNU named variadic parameter. */
                    t++;
                    m->variadic = true;
                }
                for (int i = 0; i < m->arity; i++)
                    if (same((Token *)params.data + i, &param))
                        error_tok(&param, "duplicate macro parameter");
                append(&params, &param, sizeof(Token));
                m->arity++;
                if (t == end || t->kind != ',' || m->variadic)
                    break;
                t++;
            }
            m->params = (Token *)params.data;
        }
        if (t == end || t->kind != ')')
            error_tok(t == end ? name : t, "expected ')' after macro parameters");
        t++;
    } else if (t < end && !(t->flags & SPACE) && opt.std && opt.std[0] == 'c') {
        error_tok(t, "expected whitespace after macro name '%s'", spelling(name));
    }
    m->body = t;
    m->n = (int)(end - t);
    if (m->n && (t->kind == TK_PASTE || end[-1].kind == TK_PASTE))
        error_tok(name, "'##' cannot begin or end a replacement list");

    if (m->function && m->n) {
        m->param = ARRAY(int, m->n);
        for (int i = 0; i < m->n; i++) {
            if (t[i].kind != TK_ID)
                continue;
            for (int j = 0; j < m->arity; j++) {
                if (same(t + i, m->params + j)) {
                    m->param[i] = j + 1;
                    break;
                }
            }
        }
        m->direct = !m->variadic && m->arity && m->arity <= DIRECT_ARGS;
        for (int i = 0; i < m->n; i++) {
            if ((t[i].kind == TK_ID && !m->param[i]) || t[i].kind == '#' ||
                t[i].kind == TK_PASTE || t[i].kind == TK_INVALID)
                m->direct = false;
            if (t[i].kind == '#' && (i + 1 == m->n || !m->param[i + 1]) && !opt.asm_input)
                error_tok(t + i, "'#' must be followed by a macro parameter");
        }
    }
    Macro *old = install(p, name, m);
    if (old && !equivalent(m, old))
        warn_tok(name, "macro '%s' redefined", spelling(name));
}

static void undef_macro(PP *p, Token *at, Token *t, Token *end) {
    if (t == end || t->kind != TK_ID)
        error_tok(at, "expected an identifier after #undef");
    check_extra(t + 1, end);
    if (equal(t, "defined"))
        error_tok(t, "'defined' cannot be used as a macro name");
    if (lookup(p, t))
        map_setn(&p->macros, t->text, t->len, NULL);
}

static Item *item(PP *p, Token *tok, Hide *hide) {
    Item *x = temp(p, sizeof(Item));
    x->tok = *tok;
    x->hide = hide;
    x->next = NULL;
    return x;
}

static void add(List *list, Item *x) {
    if (list->last)
        list->last->next = x;
    else
        list->head = x;
    list->last = x;
}

static Item *copy_list(PP *p, Item *x) {
    List r = {0};
    for (; x; x = x->next)
        add(&r, item(p, &x->tok, x->hide));
    return r.head;
}

static Token *peek(Input *in) {
    if (in->pending)
        return &in->pending->tok;
    return in->raw == in->end ? NULL : in->raw;
}

static Item *take(PP *p, Input *in) {
    Item *x = in->pending;
    if (x) {
        in->pending = x->next;
        x->next = NULL;
    } else {
        x = item(p, in->raw++, NULL);
    }
    x->tok.flags |= in->gap;
    in->gap = 0;
    return x;
}

static bool consume(PP *p, Input *in, int kind) {
    Token *t = peek(in);
    if (!t || t->kind != kind)
        return false;
    take(p, in);
    return true;
}

static bool contains(Hide *h, Macro *m) {
    for (; h; h = h->next)
        if (h->macro == m)
            return true;
    return false;
}

static Hide *hide(PP *p, Hide *h, Macro *m) {
    Hide *next = temp(p, sizeof(Hide));
    next->macro = m;
    next->next = h;
    return next;
}

static Hide *intersect(PP *p, Hide *a, Hide *b) {
    if (a == b || !a || !b)
        return a == b ? a : NULL;
    Hide *both = NULL;
    for (; a; a = a->next)
        if (contains(b, a->macro))
            both = hide(p, both, a->macro);
    return both;
}

static Hide *unite(PP *p, Hide *a, Hide *b) {
    if (!b || a == b)
        return a;
    for (; a; a = a->next)
        if (!contains(b, a->macro))
            b = hide(p, b, a->macro);
    return b;
}

static void escape(Buf *b, const char *s, int n) {
    for (int i = 0; i < n; i++) {
        if (s[i] == '"' || s[i] == '\\')
            byte(b, '\\');
        byte(b, s[i]);
    }
}

static char *stringify(Item *x) {
    Buf b = {0};
    byte(&b, '"');
    for (; x; x = x->next) {
        Token *t = &x->tok;
        if (b.len > 1 && (t->flags & (SPACE | BOL)))
            byte(&b, ' ');
        if (t->kind == TK_STR || t->kind == TK_CHAR)
            escape(&b, t->text, t->len);
        else
            append(&b, t->text, t->len);
    }
    byte(&b, '"');
    return cstr(&b);
}

static bool id_suffix(Token *b) {
    if (b->kind == TK_ID)
        return true;
    if (b->kind != TK_NUM)
        return false;
    for (int i = 0; i < b->len; i++) {
        unsigned char c = b->text[i];
        if ((unsigned)c - '0' >= 10 && (c | 32u) - 'a' >= 26 && c != '_')
            return false;
    }
    return true;
}

static bool paste(PP *p, Item *left, Item *right) {
    Token *a = &left->tok, *b = &right->tok;
    size_t len = (size_t)a->len + b->len;
    if (len > INT_MAX)
        error_tok(a, "pasted token is too long");
    char *text = alloc(len + 8);
    memcpy(text, a->text, a->len);
    memcpy(text + a->len, b->text, b->len);
    /* The usual prefix ## name and name ## index form an identifier
       directly. Other cases need to be re-lexed, including literal prefixes. */
    if (a->kind == TK_ID && id_suffix(b)) {
        a->text = text;
        a->len = (int)len;
    } else {
        if (opt.asm_input && a->kind == '/' && b->kind == '*')
            return false;
        Source *s = NEW(Source);
        s->path = "<paste>";
        s->text = text;
        s->len = len;
        int count;
        Token *merged = lex(s, &count);
        if (count != 1 || merged->kind == TK_INVALID || (size_t)merged->len != len) {
            /* Assemblers accept adjacent tokens such as % ## reg. Keep
               both available for rescanning when they form no C token. */
            if (opt.asm_input)
                return false;
            error_tok(a, "'%s' and '%s' do not form one preprocessing token",
                      spelling(a), spelling(b));
        }
        a->kind = merged->kind;
        a->text = merged->text;
        a->len = merged->len;
    }
    left->hide = intersect(p, left->hide, right->hide);
    return true;
}

static Arg *arguments(PP *p, Input *in, Item *at, Macro *m, Hide **close) {
    Arg *args = temp(p, sizeof(Arg) * (size_t)(m->arity + 1));
    memset(args, 0, sizeof(Arg) * (size_t)(m->arity + 1));
    List arg = {0};
    int n = 0, depth = 0;
    for (;;) {
        if (!peek(in) && !(in->source && next_run(p, in)))
            error_tok(&at->tok, "unterminated invocation of macro '%s'", spelling(&at->tok));
        Item *x = take(p, in);
        int k = x->tok.kind;
        if (!depth && k == ')') {
            *close = x->hide;
            if (arg.head || m->arity || n)
                args[n++].raw = arg.head;
            break;
        }
        if (!depth && k == ',' && !(m->variadic && n == m->arity - 1)) {
            if (n >= m->arity)
                error_tok(&at->tok, "too many arguments to macro '%s'", spelling(&at->tok));
            args[n++].raw = arg.head;
            arg.head = NULL;
            arg.last = NULL;
            continue;
        }
        if (k == '(')
            depth++;
        if (k == ')')
            depth--;
        add(&arg, x);
    }
    if (m->variadic && n == m->arity - 1) {
        if (opt.std && opt.std[0] == 'c')
            error_tok(&at->tok, "missing variadic argument to macro '%s'", spelling(&at->tok));
        args[n++].omitted = true;
    }
    if (n != m->arity)
        error_tok(&at->tok, "macro '%s' expects %d argument%s, got %d",
                  spelling(&at->tok), m->arity, m->arity == 1 ? "" : "s", n);
    return args;
}

static Item *expanded(PP *p, Arg *arg, bool condition) {
    if (!arg->ready) {
        /* Most arguments are already fully expanded. Their leading space
           is outside the argument and is ignored by both # and ##. */
        if (arg->raw)
            arg->raw->tok.flags = 0;
        Item *candidate = arg->raw;
        while (candidate &&
               (candidate->tok.kind != TK_ID || !lookup(p, &candidate->tok)) &&
               !(condition && equal(&candidate->tok, "defined")))
            candidate = candidate->next;
        if (!candidate) {
            arg->ready = true;
            arg->expanded = arg->raw;
            return arg->expanded;
        }
        Input in = {0};
        List out = {0};
        in.pending = copy_list(p, arg->raw);
        expand(p, &in, NULL, &out, condition);
        arg->expanded = out.head;
        arg->trailing = out.trailing;
        arg->ready = true;
    }
    return arg->expanded;
}

static List substitute(PP *p, Macro *m, Arg *args, Token *at,
                       int start, int end, bool condition) {
    List result = {0};
    Item *left = NULL;
    bool join = false;
    for (int i = start; i < end; i++) {
        Token *t = m->body + i;
        if (t->kind == TK_PASTE) {
            if (join || i == start || i + 1 == end)
                error_tok(t, "expected an operand to '##'");
            join = true;
            continue;
        }
        int before = result.trailing;
        if (!join)
            before |= i == start ? (start ? 0 : at->flags) : t->flags;
        if (m->variadic && t->kind == ',' && i + 2 < end &&
            t[1].kind == TK_PASTE && m->param[i + 2] == m->arity) {
            /* GNU ', ## args' removes the comma for omitted arguments only. */
            Arg *last = &args[m->arity - 1];
            if (last->omitted || (!last->raw && m->arity == 1 &&
                                 (!opt.std || opt.std[0] != 'c'))) {
                i += 2;
                result.trailing = before;
                left = NULL;
                continue;
            }
            i++; /* do not paste the comma to the next token */
        }
        List part = {0};
        int param = m->param ? m->param[i] : 0;
        if (m->function && t->kind == '#' && i + 1 < end && m->param[i + 1]) {
            Item *s = item(p, at, NULL);
            replace(&s->tok, TK_STR, stringify(args[m->param[++i] - 1].raw));
            add(&part, s);
        } else if (param) {
            Arg *a = &args[param - 1];
            bool raw = join || (i + 1 < end && t[1].kind == TK_PASTE);
            Item *v = raw ? a->raw : expanded(p, a, condition);
            if (!raw) {
                if (v)
                    before |= v->tok.flags;
                part.trailing = a->trailing;
            }
            for (; v; v = v->next)
                add(&part, item(p, &v->tok, v->hide));
        } else if (m->variadic && t->kind == TK_ID && equal(t, "__VA_OPT__")) {
            int from = i + 2;
            if (i + 1 == end || t[1].kind != '(')
                error_tok(t, "expected '(' after __VA_OPT__");
            int depth = 1;
            for (i = from; i < end; i++) {
                if (m->body[i].kind == '(')
                    depth++;
                if (m->body[i].kind == ')' && !--depth)
                    break;
                if (m->body[i].kind == TK_ID && equal(m->body + i, "__VA_OPT__"))
                    error_tok(t, "__VA_OPT__ cannot nest");
            }
            if (i == end)
                error_tok(t, "unterminated __VA_OPT__");
            if (expanded(p, &args[m->arity - 1], condition))
                part = substitute(p, m, args, at, from, i, condition);
            if (part.head)
                before |= part.head->tok.flags;
        } else {
            Item *lit = item(p, t, NULL);
            lit->tok.line = at->line;
            lit->tok.file = at->file;
            add(&part, lit);
        }

        /* Whitespace surrounding a disappearing argument still separates
           its neighbors if the result is subsequently stringized. */
        result.trailing = part.trailing;
        if (part.head)
            part.head->tok.flags = before;
        else
            result.trailing |= before;
        /* A NULL operand is a placemarker. Keep it separate from result.last
           so an empty argument cannot accidentally paste an earlier token. */
        if (join && left && part.head && paste(p, left, part.head))
            part.head = part.head->next;
        if (part.head) {
            if (result.last)
                result.last->next = part.head;
            else
                result.head = part.head;
            left = result.last = part.last;
        } else if (!join) {
            left = NULL;
        }
        join = false;
    }
    return result;
}

static char *destringize(Token *t) {
    if (t->kind != TK_STR)
        error_tok(t, "expected string literal");
    const char *s = memchr(t->text, '"', t->len);
    const char *end = t->text + t->len - 1;
    char *out = alloc(t->len + 1);
    int n = 0;
    for (s++; s < end; s++) {
        if (*s == '\\' && (s[1] == '"' || s[1] == '\\'))
            s++;
        out[n++] = *s;
    }
    return out;
}

static Token *pragma(PP *p, Token *t, Token *end) {
    if (t == end)
        return NULL;
    if (equal(t, "once")) {
        File *f = p->frame->file;
        map_set(&p->once, f->identity, f);
        return NULL;
    }
    if (equal(t, "push_macro") || equal(t, "pop_macro")) {
        if (end - t != 4 || t[1].kind != '(' || t[2].kind != TK_STR || t[3].kind != ')') {
            warn_tok(t, "expected a parenthesized macro name string");
            return NULL;
        }
        char *name = destringize(t + 2);
        Saved *top = map_get(&p->saved, name);
        if (equal(t, "push_macro")) {
            Saved *s = NEW(Saved);
            s->macro = map_get(&p->macros, name);
            s->prev = top;
            map_set(&p->saved, name, s);
        } else if (top) {
            Token key = *t;
            replace(&key, TK_ID, name);
            if (!key.len)
                warn_tok(t, "empty macro name");
            else
                install(p, &key, top->macro);
            map_set(&p->saved, name, top->prev);
        }
        return NULL;
    }
    if (end - t >= 2 && equal(t, "GCC") && equal(t + 1, "visibility")) {
        Token *at = t;
        t += 2;
        if (end - t == 4 && equal(t, "push") && t[1].kind == '(' && t[3].kind == ')') {
            t += 2;
            if (visibility_named(spelling(t)) == VIS_INVALID)
                error_tok(t, "unknown visibility '%s'", spelling(t));
        } else if (end - t != 1 || !equal(t, "pop")) {
            error_tok(at, "expected #pragma GCC visibility push(name) or pop");
        }
        Token *result = NEW(Token);
        *result = *t;
        result->kind = TK_VISIBILITY;
        result->flags = BOL;
        return result;
    }
    if (!equal(t, "pack"))
        return NULL;

    Token *at = t++;
    if (end - t < 2 || t->kind != '(' || end[-1].kind != ')')
        error_tok(at, "expected #pragma pack(...)");
    t++;
    end--;
    int align = 0;
    if (t < end && (equal(t, "push") || equal(t, "pop"))) {
        bool save = equal(t++, "push");
        Token *name = NULL;
        if (t < end && (t++)->kind != ',')
            error_tok(t - 1, "expected ',' in #pragma pack");
        if (t < end && t->kind == TK_ID) {
            name = t++;
            if (t < end && (t++)->kind != ',')
                error_tok(t - 1, "expected ',' in #pragma pack");
        }
        if (save) {
            Pack *slot = NEW(Pack);
            slot->prev = p->pack_stack;
            slot->value = p->pack;
            slot->name = name;
            p->pack_stack = slot;
        } else {
            Pack *slot = p->pack_stack;
            while (slot && name && (!slot->name || !same(name, slot->name)))
                slot = slot->prev;
            if (slot) {
                p->pack = slot->value;
                p->pack_stack = slot->prev;
            } else {
                warn_tok(at, "#pragma pack(pop) without matching push");
            }
        }
        align = p->pack;
    }
    if (t < end) {
        if (t + 1 != end || t->kind != TK_NUM ||
            !(equal(t, "0") || equal(t, "1") || equal(t, "2") ||
              equal(t, "4") || equal(t, "8") || equal(t, "16")))
            error_tok(t, "expected packing alignment of 0, 1, 2, 4, 8 or 16");
        align = t->len == 2 ? 16 : t->text[0] - '0';
    }
    p->pack = align;
    Token *result = NEW(Token);
    *result = *at;
    result->flags = BOL;
    replace(result, TK_PACK, format("%d", align));
    return result;
}

static void date_time(PP *p) {
    if (p->date)
        return;
    /* A reproducible build can select the UTC timestamp explicitly. */
    char *epoch = getenv("SOURCE_DATE_EPOCH");
    time_t now = time(NULL);
    struct tm *tm;
    if (epoch && *epoch) {
        char *end;
        now = strtoll(epoch, &end, 10);
        if (now < 0 || *end || now > 253402300799LL)
            fatal("invalid SOURCE_DATE_EPOCH");
        tm = gmtime(&now);
    } else {
        tm = localtime(&now);
    }
    if (!tm)
        fatal("cannot determine compilation time");
    static const char *months[] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    p->date = format("\"%s %2d %04d\"", months[tm->tm_mon], tm->tm_mday,
                     tm->tm_year + 1900);
    p->time = format("\"%02d:%02d:%02d\"", tm->tm_hour, tm->tm_min, tm->tm_sec);
}

static bool supported(Token *t, int special) {
    static const char *builtins[] = {
        "__builtin_va_start", "__builtin_va_arg", "__builtin_va_end", "__builtin_va_copy",
        "__builtin_offsetof", "__builtin_expect", "__builtin_unreachable",
        "__builtin_types_compatible_p", "__builtin_constant_p", "__builtin_alloca",
        "__builtin_choose_expr",
        "__builtin_bswap16", "__builtin_bswap32", "__builtin_bswap64",
        "__builtin_clz", "__builtin_clzl", "__builtin_clzll",
        "__builtin_ctz", "__builtin_ctzl", "__builtin_ctzll",
        "__builtin_popcount", "__builtin_popcountl", "__builtin_popcountll",
        "__builtin_ffs", "__builtin_ffsl", "__builtin_ffsll",
        "__builtin_add_overflow", "__builtin_sub_overflow", "__builtin_mul_overflow",
        "__builtin_add_overflow_p", "__builtin_sub_overflow_p", "__builtin_mul_overflow_p",
        "__builtin_sadd_overflow", "__builtin_saddl_overflow", "__builtin_saddll_overflow",
        "__builtin_ssub_overflow", "__builtin_ssubl_overflow", "__builtin_ssubll_overflow",
        "__builtin_smul_overflow", "__builtin_smull_overflow", "__builtin_smulll_overflow",
        "__builtin_uadd_overflow", "__builtin_uaddl_overflow", "__builtin_uaddll_overflow",
        "__builtin_usub_overflow", "__builtin_usubl_overflow", "__builtin_usubll_overflow",
        "__builtin_umul_overflow", "__builtin_umull_overflow", "__builtin_umulll_overflow",
        "__builtin_object_size", "__builtin_expect_with_probability", "__builtin_prefetch",
        "__builtin_return_address", "__builtin_frame_address", "__builtin_extract_return_addr",
        "__builtin_frob_return_addr", "__builtin_assume_aligned", "__builtin_isdigit",
        "__builtin_alloca_uninitialized", "__builtin_trap",
        "__atomic_is_lock_free", "__atomic_always_lock_free",
        "__builtin_memcpy", "__builtin_memmove", "__builtin_memset",
        "__builtin_memcmp", "__builtin_memchr", "__builtin_strlen",
        "__builtin_strcmp", "__builtin_strncmp", "__builtin_strcpy",
        "__builtin_strncpy", "__builtin_strcat", "__builtin_strncat",
        "__builtin_strchr", "__builtin_strrchr", "__builtin_strstr",
        "__builtin_malloc", "__builtin_calloc", "__builtin_realloc", "__builtin_free",
        "__builtin_abs", "__builtin_labs", "__builtin_llabs", "__builtin_abort",
        "__builtin_exit", "__builtin_puts", "__builtin_putchar", "__builtin_printf",
        "__builtin_sprintf", "__builtin_snprintf"
    };
    static const char *native64[] = {
        "__builtin_ms_va_start", "__builtin_ms_va_copy", "__builtin_ms_va_end",
        "__builtin_fpclassify", "__builtin_isnormal",
        "__builtin_isgreater", "__builtin_isgreaterequal",
        "__builtin_isless", "__builtin_islessequal",
        "__builtin_islessgreater", "__builtin_isunordered",
        "__builtin_complex", "__builtin_creal", "__builtin_crealf", "__builtin_creall",
        "__builtin_cimag", "__builtin_cimagf", "__builtin_cimagl",
        "__builtin_conj", "__builtin_conjf", "__builtin_conjl",
        "__builtin_nan", "__builtin_nanf", "__builtin_nanl",
        "__builtin_inf", "__builtin_inff", "__builtin_infl",
        "__builtin_huge_val", "__builtin_huge_valf", "__builtin_huge_vall",
        "__builtin_isnan", "__builtin_isnanf", "__builtin_isnanl",
        "__builtin_isinf", "__builtin_isinff", "__builtin_isinfl",
        "__builtin_isfinite", "__builtin_isfinitef", "__builtin_isfinitel",
        "__builtin_signbit", "__builtin_signbitf", "__builtin_signbitl",
        "__builtin_fabs", "__builtin_fabsf", "__builtin_fabsl",
        "__builtin_sqrt", "__builtin_sqrtf", "__builtin_sqrtl",
        "__atomic_load_n", "__atomic_store_n", "__atomic_exchange_n",
        "__atomic_compare_exchange_n", "__atomic_fetch_add", "__atomic_fetch_sub",
        "__atomic_fetch_and", "__atomic_fetch_or", "__atomic_fetch_xor",
        "__atomic_thread_fence", "__atomic_signal_fence",
        "__c11_atomic_fetch_add", "__c11_atomic_fetch_sub"
    };
    static const char *attrs[] = {
        "aligned", "packed", "constructor", "destructor",
        "weak", "visibility", "unused", "noreturn",
        "used", "mode", "alias", "gnu_inline", "always_inline", "noinline",
        "section", "transparent_union", "cleanup"
    };
    if (special == HAS_BUILTIN) {
        for (size_t i = 0; i < COUNT(builtins); i++)
            if (equal(t, builtins[i]))
                return true;
        if (!ilp32())
            for (size_t i = 0; i < COUNT(native64); i++)
                if (equal(t, native64[i]))
                    return true;
    } else if (special == HAS_ATTRIBUTE) {
        Token name = *t;
        if (name.len > 4 && !memcmp(name.text, "__", 2) &&
            !memcmp(name.text + name.len - 2, "__", 2)) {
            name.text += 2;
            name.len -= 4;
        }
        if (ilp32() && equal(&name, "regparm"))
            return true;
        if (!ilp32() && (equal(&name, "ms_abi") || equal(&name, "sysv_abi")))
            return true;
        for (size_t i = 0; i < COUNT(attrs); i++)
            if (equal(&name, attrs[i]))
                return true;
    }
    return false;
}

static bool special_macro(PP *p, Token *t, int kind, Arg *args) {
    switch (kind) {
    case LINE: replace(t, TK_NUM, format("%d", t->line)); break;
    case FILE_NAME: replace(t, TK_STR, quote_filename(t->file->path)); break;
    case BASE_FILE: replace(t, TK_STR, quote_filename(p->base)); break;
    case BASENAME: {
        char *name = strrchr(t->file->path, '/');
        replace(t, TK_STR, quote_filename(name ? name + 1 : t->file->path));
        break;
    }
    case LEVEL: replace(t, TK_NUM, format("%d", p->frame->level)); break;
    case COUNTER: replace(t, TK_NUM, format("%u", p->counter++)); break;
    case DATE:
    case TIME:
        date_time(p);
        replace(t, TK_STR, kind == DATE ? p->date : p->time);
        break;
    case PRAGMA: {
        Item *x = expanded(p, args, false);
        if (!x || x->next || x->tok.kind != TK_STR)
            error_tok(t, "_Pragma requires one string literal");
        char *value = destringize(&x->tok);
        int count;
        Token *body = generated("<_Pragma>", value, strlen(value), &count);
        for (int i = 0; i < count; i++) {
            body[i].line = t->line;
            body[i].file = t->file;
        }
        Token *directive = pragma(p, body, body + count);
        if (!directive)
            return false;
        *t = *directive;
        break;
    }
    case HAS_INCLUDE:
    case HAS_NEXT: {
        Item *x = args->raw;
        if (x && x->tok.kind != '<' && x->tok.kind != TK_STR)
            x = expanded(p, args, false);
        Buf b = {0};
        for (; x; x = x->next)
            append(&b, &x->tok, sizeof(Token));
        bool quote;
        char *name = header_name(t, (Token *)b.data, (int)(b.len / sizeof(Token)), &quote);
        int index;
        File *f = find_header(p, name, quote, kind == HAS_NEXT, &index);
        replace(t, TK_NUM, f ? "1" : "0");
        break;
    }
    default: {
        Item *x = expanded(p, args, false);
        bool ok = x && !x->next && supported(&x->tok, kind);
        replace(t, TK_NUM, ok ? "1" : "0");
        break;
    }
    }
    return true;
}

static void defined_operator(PP *p, Input *in, Token *t) {
    bool paren = consume(p, in, '(');
    if (!peek(in) || peek(in)->kind != TK_ID)
        error_tok(t, "expected identifier after 'defined'");
    bool known = lookup(p, &take(p, in)->tok) != NULL;
    if (paren && !consume(p, in, ')'))
        error_tok(t, "expected ')' after 'defined' operand");
    replace(t, TK_NUM, known ? "1" : "0");
}

/* A substitution made exclusively of operators, literals and parameters
   cannot need a rescan if none of its argument identifiers are macros.
   Verify that property, arity and delimiters before emitting anything.
   All other invocations take the general path with prescan and hidesets. */
static bool direct_call(PP *p, Input *in, Macro *m, Buf *flat) {
    Token *call = in->raw, *t = call + 1, *end = in->end;
    if (t == end || t->kind != '(')
        return false;
    t++;

    /* Match the one-based parameter indices recorded in m->param. */
    struct { Token *first; int n; } args[DIRECT_ARGS + 1];
    for (int i = 1; i <= m->arity; i++) {
        Token *first = t;
        int depth = 0;
        while (t != end) {
            int k = t->kind;
            if (!depth && (k == ',' || k == ')'))
                break;
            if (k == TK_INVALID || (k == TK_ID && MAYBE_MACRO(p, t) && lookup(p, t)))
                return false;
            if (k == '(')
                depth++;
            else if (k == ')')
                depth--;
            t++;
        }
        if (t == first || t == end || t->kind != (i == m->arity ? ')' : ','))
            return false;
        args[i].first = first;
        args[i].n = (int)(t - first);
        t++;
    }

    size_t count = m->n;
    for (int i = 0; i < m->n; i++)
        if (m->param[i])
            count += args[m->param[i]].n - 1;
    if (count > INT_MAX)
        error_tok(call, "macro expansion is too large");
    reserve_stream(flat, count * sizeof(Token));
    Token *dst = (Token *)(flat->data + flat->len);
    Token *start = dst;
    for (int i = 0; i < m->n; i++) {
        Token *body = m->body + i;
        int arg = m->param[i];
        if (arg) {
            memcpy(dst, args[arg].first, (size_t)args[arg].n * sizeof(Token));
            dst->flags = body->flags;
            dst += args[arg].n;
        } else {
            *dst = *body;
            dst->file = call->file;
            dst->line = call->line;
            dst++;
        }
    }
    start->flags = call->flags;
    flat->len += count * sizeof(Token);
    in->raw = t;
    return true;
}

static void emit_tokens(Buf *b, Token *t, size_t n) {
    size_t bytes = n * sizeof(Token);
    if (bytes > b->cap - b->len)
        reserve_stream(b, bytes);
    if (n == 1)
        *(Token *)(b->data + b->len) = *t;
    else
        memcpy(b->data + b->len, t, bytes);
    b->len += bytes;
}

static void expand(PP *p, Input *in, Buf *flat, List *out, bool condition) {
    if (++p->depth > 512)
        error_tok(peek(in), "macro arguments nested too deeply");

    while (in->pending || in->raw != in->end) {
        Macro *hit = NULL;
        /* Copy unchanged runs from the input in bulk. This is the common
           path for both large source files and ordinary header declarations. */
        if (!in->pending && flat) {
            /* A directive in a macro argument can itself expand macros.
               Its caller still owns pending tokens in the scratch pool. */
            if (p->depth == 1)
                reset_temp(p);
            if (!in->gap) {
                Token *start = in->raw;
                Token *t = start, *end = in->end;
                while (t != end) {
                    if (t->kind == TK_INVALID)
                        break;
                    if (t->kind == TK_ID) {
                        if (MAYBE_MACRO(p, t))
                            hit = lookup(p, t);
                        if (hit || (condition && equal(t, "defined")))
                            break;
                    }
                    t++;
                }
                in->raw = t;
                if (start != t)
                    emit_tokens(flat, start, (size_t)(t - start));
                if (t == end)
                    break;
                if (hit && hit->direct && !condition && direct_call(p, in, hit, flat))
                    continue;
            }
        }

        Item *x = take(p, in);
        Token *t = &x->tok;
        Macro *m = hit;
        if (!m && t->kind == TK_ID)
            m = lookup(p, t);
        if (condition && t->kind == TK_ID && equal(t, "defined")) {
            defined_operator(p, in, t);
        } else if (m && !contains(x->hide, m) && (!m->function || consume(p, in, '('))) {
            Hide *set = x->hide;
            Arg *args = NULL;
            if (m->function) {
                Hide *close = NULL;
                args = arguments(p, in, x, m, &close);
                /* A function-like call can consume tokens beyond the current
                   replacement list. Only suppress macros disabled at both
                   the name and closing parenthesis of this invocation. */
                set = intersect(p, set, close);
            }
            if (m->special) {
                if (!special_macro(p, t, m->special, args)) {
                    in->gap |= t->flags;
                    continue;
                }
            } else if (!m->function && m->n == 1 && m->body->kind != TK_ID) {
                t->kind = m->body->kind;
                t->text = m->body->text;
                t->len = m->body->len;
            } else {
                List replacement = substitute(p, m, args, t, 0, m->n, condition);
                if (replacement.head) {
                    if (replacement.trailing && peek(in)) {
                        Item *following = take(p, in);
                        following->tok.flags |= replacement.trailing;
                        following->next = in->pending;
                        in->pending = following;
                    } else if (out) {
                        out->trailing |= replacement.trailing;
                    }
                    set = hide(p, set, m);
                    /* Adjacent tokens from the same argument commonly share
                       an immutable hide set. Compute their union once. */
                    Hide *last = NULL, *merged = set;
                    for (Item *y = replacement.head; y; y = y->next) {
                        if (y->hide != last) {
                            last = y->hide;
                            merged = last ? unite(p, last, set) : set;
                        }
                        y->hide = merged;
                    }
                    replacement.last->next = in->pending;
                    in->pending = replacement.head;
                } else {
                    in->gap |= t->flags | replacement.trailing;
                }
                continue;
            }
        }
        if (flat) {
            if (t->kind == TK_INVALID && !opt.asm_input)
                error_tok(t, "invalid preprocessing token '%s'", spelling(t));
            if (flat->cap - flat->len < sizeof(Token))
                reserve_stream(flat, sizeof(Token));
            *(Token *)(flat->data + flat->len) = *t;
            flat->len += sizeof(Token);
        } else {
            add(out, x);
        }
    }
    if (out)
        out->trailing |= in->gap;
    p->depth--;
}

static void expand_range(PP *p, Token *t, Token *end, Buf *out, bool condition) {
    Input in = {0};
    in.raw = t;
    in.end = end;
    expand(p, &in, out, NULL, condition);
}

static bool conditional(PP *p, Token *at, Token *t, Token *end) {
    if (equal(at, "if") || equal(at, "elif")) {
        Buf b = {0};
        expand_range(p, t, end, &b, true);
        if (!b.len)
            error_tok(at, "empty expression in #%s", spelling(at));
        return pp_if((Token *)b.data, (int)(b.len / sizeof(Token)));
    }
    if (t == end || t->kind != TK_ID)
        error_tok(at, "expected an identifier after #%s", spelling(at));
    check_extra(t + 1, end);
    bool defined = lookup(p, t) != NULL;
    return equal(at, "ifdef") || equal(at, "elifdef") ? defined : !defined;
}

/* Embedded header names can also be spelled, for example, ./stdio.h or
   sys/../stdio.h. Resolve components within the resource namespace only. */
static const char *resource_name(const char *path) {
    char *name = copystr(path, strlen(path));
    char *start = name + 6, *out = start;
    const char *s = path + 6;
    while (*s) {
        while (*s == '/')
            s++;
        const char *part = s;
        while (*s && *s != '/')
            s++;
        size_t len = (size_t)(s - part);
        if (!len || (len == 1 && *part == '.'))
            continue;
        if (len == 2 && part[0] == '.' && part[1] == '.') {
            if (out == start)
                return NULL;
            while (out != start && out[-1] != '/')
                out--;
            if (out != start)
                out--;
            continue;
        }
        if (out != start)
            *out++ = '/';
        memcpy(out, part, len);
        out += len;
    }
    *out = 0;
    return name;
}

/* Files are cached by spelling so a repeated inclusion can reuse the lexer
   result, including for intentionally re-included X-macro headers. For
   #pragma once, compare filesystem identities as well (aliases, symlinks). */
static File *candidate(PP *p, const char *path) {
    bool builtin = path[0] == '@' && !strncmp(path, "@haya/", 6);
    File *f = map_get(&p->files, path);
    if (f)
        return f;
    struct stat st = {0};
    if (builtin) {
        size_t len;
        if (!bundled(path, &len)) {
            if (strstr(path, "//") || strstr(path, "/.")) {
                const char *canonical = resource_name(path);
                if (canonical && strcmp(path, canonical))
                    return candidate(p, canonical);
            }
            errno = ENOENT;
            return NULL;
        }
        st.st_size = (int64_t)len;
    } else {
        if (stat(path, &st) != 0)
            return NULL;
        if (S_ISDIR(st.st_mode)) {
            errno = EISDIR;
            return NULL;
        }
    }
    f = NEW(File);
    /* Keep only immutable phase-3 tokens across translation units. A
       fresh wrapper isolates include guards, dependencies and #line views. */
    f->cacheable = p->base && opt.header_cache && (builtin || S_ISREG(st.st_mode));
    f->strict = opt.std && opt.std[0] == 'c';
    f->assembly = opt.asm_input;
    File *cached = f->cacheable ? map_get(opt.header_cache, path) : NULL;
    if (cached && cached->strict == f->strict && cached->assembly == f->assembly &&
        cached->dev == st.st_dev && cached->ino == st.st_ino &&
        cached->bytes == st.st_size && cached->seconds == st.st_mtim.tv_sec &&
        cached->nanoseconds == st.st_mtim.tv_nsec) {
        *f = *cached;
        f->guard = NULL;
        f->shared = true;
        map_set(&p->files, path, f);
        return f;
    }
    f->dev = st.st_dev;
    f->ino = st.st_ino;
    f->bytes = st.st_size;
    f->seconds = st.st_mtim.tv_sec;
    f->nanoseconds = st.st_mtim.tv_nsec;
    f->src = NEW(Source);
    f->src->path = (char *)path;
    f->identity = builtin ? (char *)path :
                  format("%lu:%lu", (unsigned long)st.st_dev, (unsigned long)st.st_ino);
    map_set(&p->files, path, f);
    return f;
}

static File *find_header(PP *p, const char *name, bool quote, bool next, int *index) {
    *index = -1;
    if (name[0] == '/')
        return candidate(p, name);
    if (quote && !next) {
        const char *from = p->frame ? p->frame->file->src->path : "";
        const char *slash = strrchr(from, '/');
        const char *local = slash ? format("%.*s%s", (int)(slash - from + 1), from, name) : name;
        File *f = candidate(p, local);
        if (f)
            return f;
    }
    int first = next && p->frame ? p->frame->search_index + 1 : 0;
    for (int i = first; i < opt.includes.len + opt.sysincludes.len; i++) {
        const char *dir = i < opt.includes.len ? opt.includes.data[i] :
                          opt.sysincludes.data[i - opt.includes.len];
        File *f = candidate(p, format("%s/%s", dir, name));
        if (f) {
            *index = i;
            return f;
        }
    }
    return NULL;
}

static char *header_name(Token *at, Token *t, int n, bool *quote) {
    if (!n)
        error_tok(at, "expected header name");
    if (t->kind == TK_STR && t->text[0] == '"') {
        *quote = true;
        if (t->len == 2)
            error_tok(t, "empty header name");
        check_extra(t + 1, t + n);
        return copystr(t->text + 1, t->len - 2);
    }
    if (t->kind != '<')
        error_tok(t, "expected \"file\" or <file>");
    *quote = false;
    Buf b = {0};
    for (int i = 1; i < n; i++) {
        if (t[i].kind == '>') {
            if (!b.len)
                error_tok(t, "empty header name");
            check_extra(t + i + 1, t + n);
            return cstr(&b);
        }
        if (t[i].flags & SPACE)
            byte(&b, ' ');
        append(&b, t[i].text, t[i].len);
    }
    error_tok(t, "expected '>' after header name");
}

static void load(File *f, const char *path) {
    Source *s = f->src;
    s->text = (char *)read_file(path, &s->len);
    if (!s->text)
        fatal("%s: %s", path, strerror(errno));
    push(&opt.deps, s->path);
    f->tokens = lex(s, &f->count);
}

static void include(PP *p, Token *at, Token *t, Token *end) {
    int n = (int)(end - t);
    if (n && t->kind != '<' && t->kind != TK_STR) {
        Buf b = {0};
        expand_range(p, t, end, &b, false);
        t = (Token *)b.data;
        n = (int)(b.len / sizeof(Token));
    }
    bool quote;
    char *name = header_name(at, t, n, &quote);
    int index;
    File *file = find_header(p, name, quote, equal(at, "include_next"), &index);
    if (!file)
        error_tok(at, "header '%s' not found", name);
    if (p->frame->level >= 256)
        error_tok(at, "include nesting exceeds 256 files");
    enter_file(p, file, index, p->frame->level + 1);
}

static void line_directive(PP *p, Token *at, Token *t, Token *end, int physical) {
    bool marker = at->kind == TK_NUM;
    Buf b = {0};
    expand_range(p, t, end, &b, false);
    t = (Token *)b.data;
    if (!b.len || t->kind != TK_NUM)
        error_tok(at, "expected decimal line number");
    end = t + b.len / sizeof(Token);
    int line = 0;
    for (int i = 0; i < t->len; i++) {
        int digit = t->text[i] - '0';
        if (digit < 0 || digit > 9 || line > (INT_MAX - digit) / 10)
            error_tok(t, "invalid #line number");
        line = line * 10 + digit;
    }
    if (!line && !marker)
        error_tok(t, "#line number must be positive");
    t++;
    Source *src = NEW(Source);
    *src = *p->frame->logical;
    src->line_delta = line - physical - 1;
    if (t != end) {
        if (t->kind != TK_STR || t->text[0] != '"')
            error_tok(t, "expected file name after line number");
        Token filename[2] = {0};
        filename[0] = *t++;
        StringLit name;
        decode_string(filename, &name);
        if (memchr(name.data, 0, name.len - 1))
            warn_tok(filename, "null character in #line filename");
        src->path = (char *)name.data;
        if (!marker)
            check_extra(t, end);
    }
    p->frame->logical = src;
}

static char *message(Token *t, Token *end) {
    Buf b = {0};
    for (; t != end; t++) {
        if (b.len && (t->flags & SPACE))
            byte(&b, ' ');
        append(&b, t->text, t->len);
    }
    return cstr(&b);
}

struct Group {
    Group *outer;
    Token *start;
    Token *guard;
    bool enabled, taken, has_else;
};

static bool active(Group *g) {
    return !g || g->enabled;
}

static void directive(PP *p, Group **state, Token *at, Token *end,
                      bool first, bool last, int physical) {
    if (at == end)
        return;
    Token *t = at + 1;
    Group *g = *state;
    char c = at->text[0];
    if (c == 'i' && (equal(at, "if") || equal(at, "ifdef") || equal(at, "ifndef"))) {
        Group *nested = NEW(Group);
        nested->start = at;
        nested->outer = g;
        nested->enabled = active(g) && conditional(p, at, t, end);
        nested->taken = nested->enabled;
        if (first && equal(at, "ifndef") && t + 1 == end)
            nested->guard = t;
        *state = nested;
    } else if (c == 'e' && (equal(at, "elif") || equal(at, "elifdef") ||
                            equal(at, "elifndef") || equal(at, "else"))) {
        if (!g)
            error_tok(at, "#%s without matching #if", spelling(at));
        if (g->has_else)
            error_tok(at, "#%s after #else", spelling(at));
        g->guard = NULL;
        g->has_else = equal(at, "else");
        if (g->has_else)
            check_extra(t, end);
        g->enabled = active(g->outer) && !g->taken &&
                     (g->has_else || conditional(p, at, t, end));
        if (g->enabled)
            g->taken = true;
    } else if (c == 'e' && equal(at, "endif")) {
        if (!g)
            error_tok(at, "#endif without matching #if");
        check_extra(t, end);
        *state = g->outer;
        if (last && g->guard)
            p->frame->file->guard = g->guard;
    } else if (!active(g)) {
        return;
    } else if (equal(at, "define")) {
        define_macro(p, at, t, end);
    } else if (equal(at, "undef")) {
        undef_macro(p, at, t, end);
    } else if (equal(at, "include") || equal(at, "include_next")) {
        include(p, at, t, end);
    } else if (equal(at, "line") || (at->kind == TK_NUM && !opt.asm_input)) {
        line_directive(p, at, at->kind == TK_NUM ? at : t, end, physical);
    } else if (equal(at, "pragma")) {
        Token *tok = pragma(p, t, end);
        if (tok && !opt.asm_input)
            emit_tokens(&p->output, tok, 1);
    } else if (equal(at, "error")) {
        error_tok(at, "#error %s", message(t, end));
    } else if (equal(at, "warning")) {
        warn_tok(at, "#warning %s", message(t, end));
    } else if (opt.asm_input) {
        /* An unrecognized '#' line is assembler text, often a comment.
           Preserve its leading '#' and allow macros in the remaining text. */
        expand_range(p, at - 1, end, &p->output, false);
    } else {
        error_tok(at, "unknown preprocessing directive #%s", spelling(at));
    }
}

#define HASH_BOL(t) ((t)->kind == '#' && ((t)->flags & BOL))

static void remap(Token *t, Source *s) {
    t->file = s;
    int64_t n = (int64_t)t->line + s->line_delta;
    t->line = n > INT_MAX ? INT_MAX : (int)n;
}

static Token *mapped(Frame *f, Token *begin, Token *end) {
    if (f->logical == f->file->src)
        return begin;
    int n = (int)(end - begin);
    Token *mapped = ARRAY(Token, n);
    for (int i = 0; i < n; i++) {
        mapped[i] = begin[i];
        remap(mapped + i, f->logical);
    }
    return mapped;
}

static void enter_file(PP *p, File *file, int search, int level) {
    if (map_get(&p->once, file->identity))
        return;
    if (file->shared) {
        file->shared = false;
        push(&opt.deps, file->src->path);
    }
    if (file->guard && lookup(p, file->guard))
        return;
    if (!file->tokens) {
        if (file->cacheable) {
            /* The immutable file and the spellings referenced by its
               tokens must survive release of this translation unit. */
            unit_arena(false);
            File *saved = NEW(File);
            *saved = *file;
            saved->src = NEW(Source);
            const char *path = file->src->path;
            saved->src->path = copystr(path, strlen(path));
            saved->identity = copystr(file->identity, strlen(file->identity));
            load(saved, path);
            map_set(opt.header_cache, saved->src->path, saved);
            *file = *saved;
            unit_arena(true);
        } else {
            load(file, file->src->path);
        }
    }
    Frame *f = NEW(Frame);
    f->parent = p->frame;
    f->file = file;
    f->logical = file->src;
    f->next = file->tokens;
    f->search_index = search;
    f->level = level;
    p->frame = f;
}

/* Return the next contiguous stretch of enabled source. While collecting
   arguments, execute intervening directives but leave ordinary tokens raw
   for the caller's prescan, stringification or token pasting. */
static bool next_run(PP *p, Input *in) {
    while (p->frame) {
        Frame *f = p->frame;
        Token *start = f->file->tokens, *end = start + f->file->count;
        Token *t = f->next;
        if (t == end) {
            if (f->group)
                error_tok(f->group->start, "unterminated #%s", spelling(f->group->start));
            /* An invocation must finish before the end of this file. */
            if (p->depth)
                return false;
            if (!f->level) {
                p->eof = *end;
                remap(&p->eof, f->logical);
            }
            p->frame = f->parent;
            continue;
        }
        Token *a = t++;
        if (HASH_BOL(a)) {
            while (t < end && !(t->flags & BOL))
                t++;
            f->next = t;
            Token *line = mapped(f, a, t);
            directive(p, &f->group, line + 1, line + (t - a),
                      a == start, t == end, t[-1].end_line);
        } else {
            while (t < end && !HASH_BOL(t))
                t++;
            f->next = t;
            if (active(f->group)) {
                in->raw = mapped(f, a, t);
                in->end = in->raw + (t - a);
                return true;
            }
        }
    }
    return false;
}

static void process(PP *p, File *file, int search, int level) {
    enter_file(p, file, search, level);
    for (;;) {
        Input in = {0};
        in.source = true;
        if (!next_run(p, &in))
            return;
        expand(p, &in, &p->output, NULL, false);
    }
}

static void constant(PP *p, const char *name, const char *value) {
    Token key = {0};
    replace(&key, TK_ID, name);
    Macro *m = NEW(Macro);
    if (strchr(value, ' ')) {
        m->body = generated("<built-in>", value, strlen(value), &m->n);
    } else if (*value) {
        m->n = 1;
        m->body = NEW(Token);
        int kind = *value == '"' ? TK_STR :
                   (*value >= '0' && *value <= '9' ? TK_NUM : TK_ID);
        replace(m->body, kind, value);
    }
    install(p, &key, m);
}

static void predefined(PP *p) {
    static const struct {
        const char *name;
        const char *value;
    } constants[] = {
        {"__HAYA__", "1"}, {"__HAYA_BUILTIN_VA_LIST__", "1"}, {"__VERSION__", "\"Haya C\""},
        {"__STDC__", "1"}, {"__STDC_UTF_16__", "1"}, {"__STDC_UTF_32__", "1"},
        {"__STDC_NO_THREADS__", "1"},

        {"__linux", "1"}, {"__linux__", "1"}, {"__unix", "1"}, {"__unix__", "1"},
        {"__ELF__", "1"},
        {"__USER_LABEL_PREFIX__", ""}, {"__REGISTER_PREFIX__", ""},
        {"__ORDER_LITTLE_ENDIAN__", "1234"}, {"__ORDER_BIG_ENDIAN__", "4321"},
        {"__ORDER_PDP_ENDIAN__", "3412"}, {"__BYTE_ORDER__", "__ORDER_LITTLE_ENDIAN__"},
        {"__FLOAT_WORD_ORDER__", "__ORDER_LITTLE_ENDIAN__"},

        {"__CHAR_BIT__", "8"}, {"__SIZEOF_SHORT__", "2"}, {"__SIZEOF_INT__", "4"},
        {"__SIZEOF_LONG_LONG__", "8"}, {"__SIZEOF_FLOAT__", "4"}, {"__SIZEOF_DOUBLE__", "8"},
        {"__SIZEOF_WINT_T__", "4"}, {"__BIGGEST_ALIGNMENT__", "16"},
        {"__INT_WIDTH__", "32"}, {"__LONG_LONG_WIDTH__", "64"}, {"__INTMAX_WIDTH__", "64"},
        {"__WINT_TYPE__", "unsigned int"},
        {"__CHAR16_TYPE__", "__UINT16_TYPE__"}, {"__CHAR32_TYPE__", "__UINT32_TYPE__"},
        {"__INT8_TYPE__", "signed char"}, {"__INT16_TYPE__", "short int"},
        {"__INT32_TYPE__", "int"},
        {"__UINT8_TYPE__", "unsigned char"}, {"__UINT16_TYPE__", "short unsigned int"},
        {"__UINT32_TYPE__", "unsigned int"},
        {"__INT_LEAST8_TYPE__", "__INT8_TYPE__"}, {"__UINT_LEAST8_TYPE__", "__UINT8_TYPE__"},
        {"__INT_LEAST16_TYPE__", "__INT16_TYPE__"}, {"__UINT_LEAST16_TYPE__", "__UINT16_TYPE__"},
        {"__INT_LEAST32_TYPE__", "__INT32_TYPE__"}, {"__UINT_LEAST32_TYPE__", "__UINT32_TYPE__"},
        {"__INT_LEAST64_TYPE__", "__INT64_TYPE__"}, {"__UINT_LEAST64_TYPE__", "__UINT64_TYPE__"},
        {"__INT_FAST8_TYPE__", "__INT8_TYPE__"}, {"__UINT_FAST8_TYPE__", "__UINT8_TYPE__"},
        {"__INT_FAST16_TYPE__", "__INTPTR_TYPE__"}, {"__UINT_FAST16_TYPE__", "__UINTPTR_TYPE__"},
        {"__INT_FAST32_TYPE__", "__INTPTR_TYPE__"}, {"__UINT_FAST32_TYPE__", "__UINTPTR_TYPE__"},
        {"__INT_FAST64_TYPE__", "__INT64_TYPE__"}, {"__UINT_FAST64_TYPE__", "__UINT64_TYPE__"},

        {"__SCHAR_MAX__", "127"}, {"__SHRT_MAX__", "32767"}, {"__INT_MAX__", "2147483647"},
        {"__INT8_MAX__", "127"}, {"__UINT8_MAX__", "255"},
        {"__INT16_MAX__", "32767"}, {"__UINT16_MAX__", "65535"},
        {"__INT32_MAX__", "2147483647"}, {"__UINT32_MAX__", "4294967295U"},
        {"__LONG_LONG_MAX__", "9223372036854775807LL"},
        {"__WINT_MAX__", "4294967295U"},
        {"__FLT_RADIX__", "2"}, {"__FLT_MANT_DIG__", "24"}, {"__DBL_MANT_DIG__", "53"},
        {"__LDBL_MANT_DIG__", "64"},

        {"__ATOMIC_RELAXED", "0"}, {"__ATOMIC_CONSUME", "1"}, {"__ATOMIC_ACQUIRE", "2"},
        {"__ATOMIC_RELEASE", "3"}, {"__ATOMIC_ACQ_REL", "4"}, {"__ATOMIC_SEQ_CST", "5"}
    }, lp64[] = {
        {"__LP64__", "1"}, {"_LP64", "1"},
        {"__x86_64__", "1"}, {"__x86_64", "1"}, {"__amd64__", "1"}, {"__amd64", "1"},
        {"__SIZEOF_INT128__", "16"}, {"__SIZEOF_LONG__", "8"}, {"__SIZEOF_LONG_DOUBLE__", "16"},
        {"__SIZEOF_POINTER__", "8"}, {"__SIZEOF_SIZE_T__", "8"}, {"__SIZEOF_PTRDIFF_T__", "8"},
        {"__LONG_WIDTH__", "64"}, {"__SIZE_WIDTH__", "64"},
        {"__INTPTR_WIDTH__", "64"}, {"__PTRDIFF_WIDTH__", "64"},
        {"__SIZE_TYPE__", "long unsigned int"}, {"__PTRDIFF_TYPE__", "long int"},
        {"__INTPTR_TYPE__", "long int"}, {"__UINTPTR_TYPE__", "long unsigned int"},
        {"__INT64_TYPE__", "long int"}, {"__UINT64_TYPE__", "long unsigned int"},
        {"__INTMAX_TYPE__", "long int"}, {"__UINTMAX_TYPE__", "long unsigned int"},
        {"__INT64_MAX__", "9223372036854775807L"}, {"__UINT64_MAX__", "18446744073709551615UL"},
        {"__INTPTR_MAX__", "__INT64_MAX__"}, {"__UINTPTR_MAX__", "__UINT64_MAX__"},
        {"__LONG_MAX__", "9223372036854775807L"}, {"__FLT_EVAL_METHOD__", "0"},
        {"__SIZE_MAX__", "18446744073709551615UL"}, {"__PTRDIFF_MAX__", "9223372036854775807L"},
        {"__INTMAX_MAX__", "9223372036854775807L"}, {"__UINTMAX_MAX__", "18446744073709551615UL"}
    }, ia32[] = {
        /* .code16gcc uses the same data model and predefines as i386. */
        {"__ILP32__", "1"}, {"_ILP32", "1"}, {"__i386__", "1"}, {"__i386", "1"},
        {"__GCC_ASM_FLAG_OUTPUTS__", "1"},
        {"__STDC_NO_COMPLEX__", "1"},
        {"__SIZEOF_LONG__", "4"}, {"__SIZEOF_LONG_DOUBLE__", "12"},
        {"__SIZEOF_POINTER__", "4"}, {"__SIZEOF_SIZE_T__", "4"}, {"__SIZEOF_PTRDIFF_T__", "4"},
        {"__LONG_WIDTH__", "32"}, {"__SIZE_WIDTH__", "32"},
        {"__INTPTR_WIDTH__", "32"}, {"__PTRDIFF_WIDTH__", "32"},
        {"__SIZE_TYPE__", "unsigned int"}, {"__PTRDIFF_TYPE__", "int"},
        {"__INTPTR_TYPE__", "int"}, {"__UINTPTR_TYPE__", "unsigned int"},
        {"__INT64_TYPE__", "long long int"}, {"__UINT64_TYPE__", "long long unsigned int"},
        {"__INTMAX_TYPE__", "long long int"}, {"__UINTMAX_TYPE__", "long long unsigned int"},
        {"__INT64_MAX__", "9223372036854775807LL"}, {"__UINT64_MAX__", "18446744073709551615ULL"},
        {"__INTPTR_MAX__", "__INT32_MAX__"}, {"__UINTPTR_MAX__", "__UINT32_MAX__"},
        {"__LONG_MAX__", "2147483647L"}, {"__FLT_EVAL_METHOD__", "2"},
        {"__SIZE_MAX__", "4294967295U"}, {"__PTRDIFF_MAX__", "2147483647"},
        {"__INTMAX_MAX__", "9223372036854775807LL"}, {"__UINTMAX_MAX__", "18446744073709551615ULL"}
    };
    static const struct {
        const char *name;
        int kind;
    } special[] = {
        {"__LINE__", LINE}, {"__FILE__", FILE_NAME}, {"__BASE_FILE__", BASE_FILE},
        {"__FILE_NAME__", BASENAME}, {"__INCLUDE_LEVEL__", LEVEL},
        {"__DATE__", DATE}, {"__TIME__", TIME}, {"__COUNTER__", COUNTER},
        {"__has_include", HAS_INCLUDE}, {"__has_include_next", HAS_NEXT},
        {"__has_builtin", HAS_BUILTIN}, {"__has_attribute", HAS_ATTRIBUTE},
        {"__has_feature", HAS_FEATURE}, {"__has_extension", HAS_FEATURE},
        {"__has_c_attribute", HAS_FEATURE}, {"_Pragma", PRAGMA}
    };
    map_reserve(&p->macros, COUNT(constants) + COUNT(special) +
                (ilp32() ? COUNT(ia32) + 4 : COUNT(lp64)));
    for (size_t i = 0; i < COUNT(constants); i++)
        constant(p, constants[i].name, constants[i].value);
    if (ilp32()) {
        for (size_t i = 0; i < COUNT(ia32); i++)
            constant(p, ia32[i].name, ia32[i].value);
        if (opt.x86_arch >= 686) {
            constant(p, "__i686__", "1");
            constant(p, "__i686", "1");
            constant(p, "__pentiumpro__", "1");
            constant(p, "__pentiumpro", "1");
        } else {
            constant(p, "__STDC_NO_ATOMICS__", "1");
        }
    } else {
        for (size_t i = 0; i < COUNT(lp64); i++)
            constant(p, lp64[i].name, lp64[i].value);
    }
    for (size_t i = 0; i < COUNT(special); i++) {
        Token name = {0};
        replace(&name, TK_ID, special[i].name);
        Macro *m = NEW(Macro);
        m->special = special[i].kind;
        if (m->special >= HAS_INCLUDE) {
            m->function = m->variadic = true;
            m->arity = 1;
        }
        install(p, &name, m);
    }
    const char *std = opt.std ? opt.std : "gnu17";
    if (*std == 'c') {
        constant(p, "__STRICT_ANSI__", "1");
    } else {
        constant(p, "unix", "1");
        constant(p, "linux", "1");
        if (ilp32())
            constant(p, "i386", "1");
    }
    if (strstr(std, "99"))
        constant(p, "__STDC_VERSION__", "199901L");
    else if (strstr(std, "11"))
        constant(p, "__STDC_VERSION__", "201112L");
    else
        constant(p, "__STDC_VERSION__", "201710L");
    constant(p, "__STDC_HOSTED__", opt.freestanding ? "0" : "1");
    constant(p, "__SIZEOF_WCHAR_T__", opt.short_wchar ? "2" : "4");
    constant(p, "__WCHAR_WIDTH__", opt.short_wchar ? "16" : "32");
    constant(p, "__WCHAR_TYPE__", opt.short_wchar ? "short unsigned int" : ilp32() ? "long int" : "int");
    constant(p, "__WCHAR_MAX__", opt.short_wchar ? "65535" : ilp32() ? "2147483647L" : "2147483647");
    constant(p, "__WCHAR_MIN__", opt.short_wchar ? "0" : "(-__WCHAR_MAX__ - 1)");
    if (opt.short_wchar)
        constant(p, "__WCHAR_UNSIGNED__", "1");
    if (opt.unsigned_char)
        constant(p, "__CHAR_UNSIGNED__", "1");
    if (opt.asm_input)
        constant(p, "__ASSEMBLER__", "1");
    if (opt.optimize)
        constant(p, "__OPTIMIZE__", "1");
}

static void command_line(PP *p) {
    for (int i = 0; i < opt.defines.len; i++) {
        const char *option = opt.defines.data[i];
        const char *name = option + 1;
        const char *source = name;
        if (!*name || *name == '=')
            fatal("empty command-line macro name");
        if (*option == 'D') {
            const char *eq = strchr(name, '=');
            source = eq ? format("%.*s %s", (int)(eq - name), name, eq + 1) :
                          format("%s 1", name);
        }
        int n;
        Token *t = generated("<command-line>", source, strcspn(source, "\r\n"), &n);
        if (*option == 'D')
            define_macro(p, t, t, t + n);
        else
            undef_macro(p, t, t, t + n);
    }
    for (int i = 0; i < opt.forced.len; i++) {
        const char *name = opt.forced.data[i];
        int index;
        File *file = find_header(p, name, true, false, &index);
        if (!file)
            fatal("header '%s' not found", name);
        process(p, file, index, 1);
    }
}

static int compare_names(const void *a, const void *b) {
    return strcmp(*(void *const *)a, *(void *const *)b);
}

/* Reconstitute active definitions in name order. Rescanning the original
   replacement spellings keeps the dump useful as a source header, even for
   macros which have been #undef'd, redefined or temporarily pushed. */
static void dump_macros(PP *p, Buf *out) {
    Vec *names = &p->names;
    qsort(names->data, names->len, sizeof(void *), compare_names);
    for (int i = 0; i < names->len; i++) {
        const char *name = names->data[i];
        if (i && !strcmp(name, names->data[i - 1]))
            continue;
        Macro *m = map_get(&p->macros, name);
        if (!m || m->special)
            continue;
        prints(out, "#define %s", name);
        if (m->function) {
            byte(out, '(');
            for (int j = 0; j < m->arity; j++) {
                if (j)
                    byte(out, ',');
                Token *param = m->params + j;
                bool last = m->variadic && j == m->arity - 1;
                if (!last || !equal(param, "__VA_ARGS__"))
                    append(out, param->text, param->len);
                if (last)
                    append(out, "...", 3);
            }
            byte(out, ')');
        }
        for (int j = 0; j < m->n; j++) {
            Token *t = m->body + j;
            if (!j || needs_space(t - 1, t))
                byte(out, ' ');
            append(out, t->text, t->len);
        }
        byte(out, '\n');
    }
}

Token *preprocess(const char *path, int *count) {
    PP *p = NEW(PP);
    File *main_file;
    if (!strcmp(path, "-")) {
        main_file = NEW(File);
        main_file->src = NEW(Source);
        main_file->src->path = "<stdin>";
        main_file->identity = "<stdin>";
    } else {
        main_file = candidate(p, path);
        if (!main_file)
            fatal("cannot open input file '%s': %s", path, strerror(errno));
    }
    p->base = main_file->src->path;
    Vec deps = {0};
    opt.deps = deps;
    load(main_file, path);
    predefined(p);
    command_line(p);

    /* A translation unit without preprocessing can use the lexer array
       directly; no second allocation or copying of those tokens. */
    Token *t = main_file->tokens;
    int n = main_file->count;
    if (!opt.forced.len) {
        int i = 0;
        while (i < n && !HASH_BOL(t + i) && t[i].kind != TK_INVALID &&
               (t[i].kind != TK_ID || !MAYBE_MACRO(p, t + i) || !lookup(p, t + i)))
            i++;
        if (i == n) {
            if (opt.macro_dump)
                dump_macros(p, opt.macro_dump);
            if (count)
                *count = n;
            return t;
        }
    }
    reserve_stream(&p->output, ((size_t)n + 4) * sizeof(Token));
    p->eof = t[n];
    process(p, main_file, -1, 0);
    if (opt.macro_dump)
        dump_macros(p, opt.macro_dump);
    size_t len = p->output.len / sizeof(Token);
    if (len > INT_MAX)
        fatal("too many preprocessed tokens");
    if (count)
        *count = (int)len;
    reserve_stream(&p->output, 4 * sizeof(Token));
    append(&p->output, &p->eof, sizeof(Token));
    zeros(&p->output, 3 * sizeof(Token));
    return (Token *)p->output.data;
}

/* A space inserted only at a token boundary cannot change a phase-4
   expression. In particular, adjacent '-' tokens must not become '--',
   and a replacement ending in '/' must not start a comment. */
static bool needs_space(Token *a, Token *b) {
    if (b->flags & SPACE)
        return true;
    if (a->text + a->len == b->text)
        return false;
    char x = a->text[a->len - 1], y = b->text[0];
    if (a->kind == TK_ID)
        return b->kind == TK_ID || b->kind == TK_NUM || b->kind == TK_STR || b->kind == TK_CHAR;
    if (a->kind == TK_NUM)
        return b->kind == TK_ID || b->kind == TK_NUM || b->kind == TK_CHAR ||
               y == '.' || (strchr("eEpP", x) && (y == '+' || y == '-'));
    if (x == '.' && (b->kind == TK_NUM || y == '.'))
        return true;
    if (y == '=' && strchr("+-*/%&|^!<>=", x))
        return true;
    if (x == y && strchr("+-&|<>#?", x))
        return true;
    return (x == '-' && y == '>') || (x == '/' && (y == '/' || y == '*')) ||
           (x == '<' && (y == ':' || y == '%')) || (x == ':' && y == '>') ||
           (x == '%' && (y == ':' || y == '>'));
}

void print_tokens(Buf *out, Token *t) {
    Token *prev = NULL;
    for (; t->kind; t++) {
        if (t->kind == TK_PACK || t->kind == TK_VISIBILITY) {
            if (prev)
                byte(out, '\n');
            if (t->kind == TK_PACK)
                prints(out, "#pragma pack(%.*s)\n", t->len, t->text);
            else if (equal(t, "pop"))
                prints(out, "#pragma GCC visibility pop\n");
            else
                prints(out, "#pragma GCC visibility push(%.*s)\n", t->len, t->text);
            prev = NULL;
            continue;
        }
        if (prev) {
            if (t->flags & BOL)
                byte(out, '\n');
            else if (needs_space(prev, t))
                byte(out, ' ');
        }
        append(out, t->text, t->len);
        prev = t;
    }
    if (prev)
        byte(out, '\n');
}
