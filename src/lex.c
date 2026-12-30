#include "base.h"

/* Keep spellings as source slices, including literal delimiters and digraphs.
   Join continued lines before tokenization and record the points where the
   physical line number advances without adding whitespace. */
typedef struct Splice Splice;
struct Splice {
    const char *at;
    Splice *next;
};

/* The contiguous Name..Digit range covers identifier bytes, including
   the literal prefixes L, U and u. Single marks punctuation that needs
   no lookahead. Non-ASCII bytes and the UCN prefix use Extended. */
enum { Extended, Name, Prefix, Digit, Space, Newline, Single, Quote, Other };
static const unsigned char category[256] = {
#define L Name
#define P Prefix
#define D Digit
#define S Space
#define N Newline
#define C Single
#define Q Quote
#define X Other
    /* 00 */ X,X,X,X,X,X,X,X,X,S,N,S,S,N,X,X,
    /* 10 */ X,X,X,X,X,X,X,X,X,X,X,X,X,X,X,X,
    /* 20 */ S,X,Q,X,L,X,X,Q,C,C,X,X,C,X,X,X,
    /* 30 */ D,D,D,D,D,D,D,D,D,D,X,C,X,X,X,C,
    /* 40 */ X,L,L,L,L,L,L,L,L,L,L,L,P,L,L,L,
    /* 50 */ L,L,L,L,L,P,L,L,L,L,L,C,Extended,C,X,L,
    /* 60 */ X,L,L,L,L,L,L,L,L,L,L,L,L,L,L,L,
    /* 70 */ L,L,L,L,L,P,L,L,L,L,L,C,X,C,C,X,
#undef L
#undef P
#undef D
#undef S
#undef N
#undef C
#undef Q
#undef X
};

#define CLASS(c) category[(unsigned char)(c)]
#define ID_BYTE(table, c) ((unsigned)(table)[(unsigned char)(c)] - Name <= Digit - Name)

static const char *after_nl(const char *p) {
    if (p[0] == '\r' && p[1] == '\n') return p + 2;
    return p + 1;
}

static char trigraph(char c) {
    switch (c) {
    case '=': return '#';
    case '/': return '\\';
    case '\'': return '^';
    case '(': return '[';
    case ')': return ']';
    case '!': return '|';
    case '<': return '{';
    case '>': return '}';
    case '-': return '~';
    }
    return 0;
}

static const char *find_byte(const char *p, char c, const char *end) {
    const char *q = memchr(p, c, end - p);
    return q ? q : end;
}

static Splice *prepare(Source *s) {
    /* Macro-generated tokens have already passed translation phases 1-2. */
    if (s->path && s->path[0] == '<' &&
        (!strcmp(s->path, "<paste>") || !strcmp(s->path, "<_Pragma>"))) return NULL;

    bool tri = opt.std && opt.std[0] == 'c' && strcmp(opt.std, "c23");
    const char *end = s->text + s->len;
    const char *p = s->text;
    const char *slash = p, *cr = p, *question = tri ? p : end;

    /* Advance three independent searches to avoid rescanning long runs when
       one character is rare. Allocate a copy only for changed text. */
    Splice *first = NULL;
    Splice **tail = &first;
    const char *run = s->text;
    char *out = NULL, *dst = NULL;
    while (p < end) {
        if (slash <= p) slash = find_byte(p, '\\', end);
        if (cr <= p) cr = find_byte(p, '\r', end);
        if (question <= p) question = find_byte(p, '?', end);
        p = slash < question ? slash : question;
        if (cr < p) p = cr;
        if (p == end) break;
        char c = *p;
        const char *next = p + 1;
        if (c == '\r') {
            c = '\n';
            next = after_nl(p);
        } else if (c == '?') {
            if (p[1] != '?' || !(c = trigraph(p[2]))) {
                p++;
                continue;
            }
            next = p + 3;
        }
        const char *q = next;
        if (c == '\\') {
            while (CLASS(*q) == Space) q++;
            if (CLASS(*q) != Newline && next == p + 1) {
                p = q;
                continue;
            }
        }
        if (!out) dst = out = alloc(s->len + 8);
        memcpy(dst, run, p - run);
        dst += p - run;
        if (c == '\\' && CLASS(*q) == Newline) {
            Splice *sp = NEW(Splice);
            sp->at = dst;
            *tail = sp;
            tail = &sp->next;
            next = after_nl(q);
        } else {
            *dst++ = c;
        }
        run = p = next;
    }
    if (out) {
        memcpy(dst, run, end - run);
        s->text = out;
        s->len = (dst - out) + (end - run);
    }
    return first;
}

/* A universal character name in an identifier denotes the same character as
   its UTF-8 spelling. Keep the ordinary ASCII scan free of conversions. */
static unsigned ucn(const char *p) {
    int n = p[1] == 'u' ? 4 : p[1] == 'U' ? 8 : 0;
    unsigned value = 0;
    for (int i = 0; i < n; i++) {
        unsigned char c = p[i + 2];
        value <<= 4;
        if (CLASS(c) == Digit) value += c - '0';
        else if ((c | 32u) - 'a' < 6) value += (c | 32u) - 'a' + 10;
        else return 0;
    }
    return value;
}

/* C11 Annex D. A combining mark can continue an identifier, but cannot
   start one. The supplementary planes all share the same upper bound. */
static bool identifier_point(unsigned v, bool first) {
    static const unsigned short ranges[][2] = {
        {0xa8,0xa8}, {0xaa,0xaa}, {0xad,0xad}, {0xaf,0xaf},
        {0xb2,0xb5}, {0xb7,0xba}, {0xbc,0xbe}, {0xc0,0xd6},
        {0xd8,0xf6}, {0xf8,0x167f}, {0x1681,0x180d}, {0x180f,0x1fff},
        {0x200b,0x200d}, {0x202a,0x202e}, {0x203f,0x2040}, {0x2054,0x2054},
        {0x2060,0x218f}, {0x2460,0x24ff}, {0x2776,0x2793}, {0x2c00,0x2dff},
        {0x2e80,0x2fff}, {0x3004,0x3007}, {0x3021,0x302f}, {0x3031,0xd7ff},
        {0xf900,0xfd3d}, {0xfd40,0xfdcf}, {0xfdf0,0xfe44}, {0xfe47,0xfffd}
    };
    if (v >= 0x10000) return v <= 0xefffd && (v & 0xffff) <= 0xfffd;
    if (first && ((v >= 0x300 && v <= 0x36f) || (v >= 0x1dc0 && v <= 0x1dff) ||
                  (v >= 0x20d0 && v <= 0x20ff) || (v >= 0xfe20 && v <= 0xfe2f)))
        return false;
    for (size_t i = 0; i < COUNT(ranges); i++) {
        if (v < ranges[i][0]) return false;
        if (v <= ranges[i][1]) return true;
    }
    return false;
}

static int extended_width(const char *p, bool first) {
    unsigned v = (unsigned char)*p;
    if (v == '\\') {
        v = ucn(p);
        if (v != '$' && !identifier_point(v, first)) return 0;
        return p[1] == 'u' ? 6 : 10;
    }
    if (v < 0xc2 || v > 0xf4) return 0;
    int n = v < 0xe0 ? 2 : v < 0xf0 ? 3 : 4;
    v &= 0x7f >> n;
    for (int i = 1; i < n; i++) {
        unsigned octet = (unsigned char)p[i];
        if ((octet & 0xc0) != 0x80) return 0;
        v = (v << 6) | (octet & 63);
    }
    if ((n == 3 && v < 0x800) || (n == 4 && v < 0x10000)) return 0;
    return identifier_point(v, first) ? n : 0;
}

static void normalize_id(Token *t) {
    const char *p = t->text;
    const char *end = p + t->len;
    char *start = alloc((size_t)t->len + 8);
    char *q = start;
    while (p < end) {
        if (*p != '\\') {
            *q++ = *p++;
            continue;
        }
        unsigned v = ucn(p);
        p += p[1] == 'u' ? 6 : 10;
        if (v < 128) {
            *q++ = v;
            continue;
        }
        if (v >= 0x10000) {
            *q++ = 0xf0 | (v >> 18);
            *q++ = 0x80 | ((v >> 12) & 63);
        } else if (v >= 0x800) {
            *q++ = 0xe0 | (v >> 12);
        } else {
            *q++ = 0xc0 | (v >> 6);
        }
        if (v >= 0x800) *q++ = 0x80 | ((v >> 6) & 63);
        *q++ = 0x80 | (v & 63);
    }
    t->text = start;
    t->len = q - start;
}

/* pp-numbers deliberately include invalid constants; interpretation is
   deferred until after the preprocessor can paste or discard them. */
static const char *number_end(const char *p, const unsigned char *classes) {
    p++;
    for (;;) {
        char c = *p;
        if ((c == 'e' || c == 'E' || c == 'p' || c == 'P') &&
            (p[1] == '-' || p[1] == '+')) p += 2;
        else if (ID_BYTE(classes, c) || c == '.') p++;
        else if (c == '\'' && ID_BYTE(classes, p[1])) p += 2;
        else if (CLASS(c) == Extended) {
            int n = extended_width(p, false);
            if (!n) return p;
            p += n;
        } else return p;
    }
}

static int punct(const char *p, Token *t) {
    /* Most punctuation is one byte; only inspect a third/fourth byte
       when the prefix admits it. */
#define OP(width, code) do { t->kind = (code); return (width); } while (0)
    char b = p[1];
    switch (*p) {
    case '.':
        if (b == '.' && p[2] == '.') OP(3, TK_ELLIPSIS);
        break;
    case '+':
        if (b == '+') OP(2, TK_INC);
        if (b == '=') OP(2, TK_ADD_EQ);
        break;
    case '-':
        if (b == '-') OP(2, TK_DEC);
        if (b == '>') OP(2, TK_ARROW);
        if (b == '=') OP(2, TK_SUB_EQ);
        break;
    case '*': if (b == '=') OP(2, TK_MUL_EQ); break;
    case '/': if (b == '=') OP(2, TK_DIV_EQ); break;
    case '^': if (b == '=') OP(2, TK_XOR_EQ); break;
    case '!': if (b == '=') OP(2, TK_NE); break;
    case '=': if (b == '=') OP(2, TK_EQ); break;
    case '#': if (b == '#') OP(2, TK_PASTE); break;
    case ':': if (b == '>') OP(2, ']'); break;
    case '&':
        if (b == '&') OP(2, TK_AND);
        if (b == '=') OP(2, TK_AND_EQ);
        break;
    case '|':
        if (b == '|') OP(2, TK_OR);
        if (b == '=') OP(2, TK_OR_EQ);
        break;
    case '<':
        if (b == '<' && p[2] == '=') OP(3, TK_SHL_EQ);
        if (b == '<') OP(2, TK_SHL);
        if (b == '=') OP(2, TK_LE);
        if (b == ':') OP(2, '[');
        if (b == '%') OP(2, '{');
        break;
    case '>':
        if (b == '>' && p[2] == '=') OP(3, TK_SHR_EQ);
        if (b == '>') OP(2, TK_SHR);
        if (b == '=') OP(2, TK_GE);
        break;
    case '%':
        if (b == '=') OP(2, TK_MOD_EQ);
        if (b == '>') OP(2, '}');
        if (b == ':' && p[2] == '%' && p[3] == ':') OP(4, TK_PASTE);
        if (b == ':') OP(2, '#');
        break;
    default: OP(1, TK_INVALID);
    }
    OP(1, *p);
#undef OP
}

Token *lex(Source *s, int *count) {
    if (s->len > INT_MAX - 4) fatal("source file too large: %s", s->path);
    Splice *splice = prepare(s);
    /* In assembler input an immediate prefix must leave the next name
       available for macro expansion, as in $OFFSET or $SYMBOL+4. */
    const unsigned char *classes = category;
    if (opt.asm_input) {
        unsigned char *assembly = alloc(sizeof(category));
        memcpy(assembly, category, sizeof(category));
        assembly['$'] = Single;
        classes = assembly;
    }
    const char *p = s->text, *end = p + s->len;
    if ((unsigned char)*p == 0xef && (unsigned char)p[1] == 0xbb &&
        (unsigned char)p[2] == 0xbf) p += 3; /* UTF-8 BOM */

    /* Most C files fit on the first pass. Reserve an EOF and three
       extra zero token slots for the parser's lookahead. */
    size_t cap = s->len / 3 + 32;
    if (cap > s->len) cap = s->len;
    Token *tokens = ARRAY(Token, cap + 4);
    Token *t = tokens, *limit = tokens + cap;
    int line = 1;
    int flags = BOL;
    for (;;) {
        while (splice && p >= splice->at) {
            line++;
            splice = splice->next;
        }
        if (p == end) {
            if (t != tokens && !(flags & BOL)) t[-1].end_line = line;
            break;
        }
        unsigned char c = (unsigned char)*p;
        unsigned cls = classes[c];
        if (cls == Space) {
            do p++; while (CLASS(*p) == Space);
            flags |= SPACE;
            continue;
        }
        if (cls == Newline) {
            /* #line applies after this logical line, including any
               splices or trailing comments crossing physical lines. */
            if (t != tokens && !(flags & BOL)) t[-1].end_line = line;
            p = after_nl(p);
            line++;
            flags = SPACE | BOL;
            continue;
        }
        if (c == '/' && p[1] == '/') {
            p += 2;
            while (p < end && CLASS(*p) != Newline) p++;
            flags |= SPACE;
            continue;
        }
        if (c == '/' && p[1] == '*') {
            const char *start = p;
            int start_line = line;
            p += 2;
            while (p < end && !(p[0] == '*' && p[1] == '/')) {
                if (CLASS(*p) == Newline) {
                    line++;
                    p = after_nl(p);
                } else p++;
            }
            if (p == end) {
                Token bad = { start, s, 2, start_line, TK_INVALID, flags, line };
                error_tok(&bad, "unterminated block comment");
            }
            p += 2;
            flags |= SPACE; /* a whole comment becomes one space */
            continue;
        }
        if (t == limit) {
            /* Every remaining token consumes at least one byte. A dense
               source can outgrow the first estimate at most once. */
            size_t max = cap + (size_t)(end - p);
            Token *larger = ARRAY(Token, max + 4);
            memcpy(larger, tokens, cap * sizeof(Token));
            tokens = larger;
            t = larger + cap;
            limit = larger + max;
        }
        t->text = p;
        t->file = s;
        t->line = line;
        t->flags = flags;
        flags = 0;

        if (cls == Prefix) {
            if (CLASS(p[1]) == Quote) {
                p++;
                cls = Quote;
            } else if (c == 'u' && p[1] == '8' && CLASS(p[2]) == Quote) {
                p += 2;
                cls = Quote;
            }
        }

        if (cls == Single) {
            t->kind = c;
            p++;
        } else if (cls == Quote) {
            char delim = *p++;
            while (p < end && *p != delim && CLASS(*p) != Newline) {
                if (*p == '\\' && p + 1 < end && CLASS(p[1]) != Newline) p++;
                p++;
            }
            if (*p == delim) {
                t->kind = delim == '"' ? TK_STR : TK_CHAR;
                p++;
            } else {
                /* A bare apostrophe can occur in ignored or #error text. */
                t->kind = TK_INVALID;
            }
        } else if (cls <= Prefix) {
            t->kind = TK_ID;
            bool escaped = false;
            while (ID_BYTE(classes, *p)) p++;
            while (CLASS(*p) == Extended) {
                int width = extended_width(p, p == t->text);
                if (!width) {
                    if (p == t->text) {
                        t->kind = TK_INVALID;
                        p++;
                    }
                    break;
                }
                if (*p == '\\') escaped = true;
                p += width;
                while (ID_BYTE(classes, *p)) p++;
            }
            if (escaped) {
                t->len = p - t->text;
                normalize_id(t);
                t++;
                continue;
            }
        } else if (cls == Digit || (c == '.' && CLASS(p[1]) == Digit)) {
            t->kind = TK_NUM;
            p = number_end(p, classes);
        } else {
            p += punct(p, t);
        }
        t->len = p - t->text;
        t++;
    }
    Token *eof = t;
    eof->text = end;
    eof->file = s;
    eof->line = line;
    eof->flags = flags;
    eof->kind = TK_EOF;
    if (count) *count = (int)(t - tokens);
    return tokens;
}
