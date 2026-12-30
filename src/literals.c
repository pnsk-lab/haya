#include "literals.h"
#include "fpconvert.h"

/* Token spellings are byte spans. Pasted tokens can have adjacent
   spellings with no whitespace or trailing sentinel. */
static unsigned digit(unsigned char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    c |= 32;
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return 16;
}

static const char *digits(Token *t, const char *p, const char *end, unsigned radix) {
    const char *start = p;
    while (p < end) {
        if (*p == '\'') {
            if (p == start || p + 1 == end || digit(p[1]) >= radix)
                error_tok(t, "misplaced digit separator");
        } else if (digit(*p) >= radix) {
            break;
        }
        p++;
    }
    return p;
}

/* Validate C grammar before handing the digit span to the shared
   converter. Hexadecimal literals require a binary exponent. */
static void fp_literal(Token *t, Number *out, bool hex) {
    const char *start = t->text;
    const char *end = start + t->len;
    const char *p = start + (hex ? 2 : 0);
    unsigned radix = hex ? 16 : 10;
    const char *a = digits(t, p, end, radix);
    bool has_digit = a != p;
    p = a;
    if (p < end && *p == '.') {
        a = ++p;
        p = digits(t, p, end, radix);
        if (p != a)
            has_digit = true;
    }
    if (!has_digit)
        error_tok(t, "missing digits in floating constant");

    if (p < end && (*p | 32) == (hex ? 'p' : 'e')) {
        p++;
        if (p < end && (*p == '+' || *p == '-'))
            p++;
        a = p;
        p = digits(t, p, end, 10);
        if (a == p)
            error_tok(t, "missing digits in exponent");
    } else if (hex) {
        error_tok(t, "hexadecimal floating constant needs a binary exponent");
    }

    out->kind = LIT_DOUBLE;
    if (p < end) {
        if (p + 1 == end && (*p == 'f' || *p == 'F'))
            out->kind = LIT_FLOAT;
        else if (p + 1 == end && (*p == 'l' || *p == 'L'))
            out->kind = LIT_LDOUBLE;
        else
            error_tok(t, "invalid suffix on floating constant");
    }

    FpValue x;
    int kind = out->kind == LIT_FLOAT ? FP_SINGLE :
               out->kind == LIT_DOUBLE ? FP_DOUBLE : FP_EXTENDED;
    fp_convert(&x, start, p, hex, kind);
    if (x.status == FP_OVERFLOW)
        warn_tok(t, "floating constant overflows to infinity");
    if (x.status == FP_UNDERFLOW)
        warn_tok(t, "floating constant underflows to zero");
    out->f = x.value;
}

/* The first representable type depends on base, suffix and target widths.
   In #if every rank has intmax_t width regardless of the target ABI. */
static void numeric(Token *t, Number *out, bool pp) {
    const char *p = t->text;
    const char *end = p + t->len;
    if (t->len == 1 && (unsigned)(*p - '0') < 10) {
        out->kind = pp ? LIT_LLONG : LIT_INT;
        out->i = *p - '0';
        return;
    }
    unsigned radix = 10;
    if (p != end && *p == '0') {
        radix = 8;
        if (p + 1 < end && (p[1] | 32) == 'x') {
            radix = 16;
            p += 2;
        } else if (p + 1 < end && (p[1] | 32) == 'b') {
            radix = 2;
            p += 2;
        }
    }

    /* Defer octal and overflow diagnostics until we know this is not a
       floating token such as 09.5 or a long significand followed by e-50. */
    const char *start = p;
    unsigned max_digit = radix == 8 ? 10 : radix;
    uint64_t value = 0;
    bool overflow = false;
    bool bad_octal = false;
    while (p < end) {
        unsigned d = digit(*p);
        if (d >= max_digit) {
            if (*p != '\'')
                break;
            if (p == start || p + 1 == end || digit(p[1]) >= max_digit)
                error_tok(t, "misplaced digit separator");
            p++;
            continue;
        }
        if (d >= radix)
            bad_octal = true;
        if (value > UINT64_MAX / 16 && value > (UINT64_MAX - d) / radix)
            overflow = true;
        value = value * radix + d;
        p++;
    }
    if (p < end && radix != 2 && (*p == '.' || (*p | 32) == (radix == 16 ? 'p' : 'e'))) {
        fp_literal(t, out, radix == 16);
        return;
    }
    if (start == p)
        error_tok(t, "missing digits in integer constant");
    if (bad_octal)
        error_tok(t, "invalid digit in octal constant");
    if (overflow)
        error_tok(t, "integer constant exceeds 64 bits");

    int rank = 0;
    bool uns = false;
    while (p < end) {
        char c = *p++;
        if ((c == 'u' || c == 'U') && !uns) {
            uns = true;
        } else if ((c == 'l' || c == 'L') && !rank) {
            rank = 1;
            if (p < end && *p == c) {
                rank = 2;
                p++;
            }
        } else {
            error_tok(t, "invalid suffix on integer constant");
        }
    }

    out->i = value;
    if (!pp && !rank && value <= UINT32_MAX) {
        if (!uns && value <= INT32_MAX) {
            out->kind = LIT_INT;
            return;
        }
        if (uns || radix != 10) {
            out->kind = LIT_UINT;
            return;
        }
    }
    if (!uns && value > INT64_MAX) {
        if (radix == 10)
            warn_tok(t, "decimal constant exceeds the signed range, using unsigned");
        uns = true;
    }
    if (!pp && ilp32() && rank < 2) {
        /* On i386, signed long has no more range than int. A nondecimal
           L constant can still take the unsigned long type. */
        if (value <= INT32_MAX)
            out->kind = uns ? LIT_ULONG : LIT_LONG;
        else if (value <= UINT32_MAX && (uns || radix != 10))
            out->kind = LIT_ULONG;
        else
            out->kind = uns ? LIT_ULLONG : LIT_LLONG;
    } else if (rank == 2 || pp)
        out->kind = uns ? LIT_ULLONG : LIT_LLONG;
    else
        out->kind = uns ? LIT_ULONG : LIT_LONG;
}

/* Ordinary and UTF-8 literals use the same encoding, but a u8 prefix
   participates in the mixed-prefix constraint for concatenated strings. */
enum { ORDINARY, UTF8, UTF16, UTF32, WIDE };

static int prefix(Token *t) {
    if (t->len < 2)
        error_tok(t, "incomplete literal");
    if (t->text[0] == 'u')
        return t->text[1] == '8' ? UTF8 : UTF16;
    if (t->text[0] == 'U')
        return UTF32;
    if (t->text[0] == 'L')
        return WIDE;
    return ORDINARY;
}

static int unit_size(int enc) {
    if (enc == UTF16 || (enc == WIDE && opt.short_wchar))
        return 2;
    return enc == UTF32 || enc == WIDE ? 4 : 1;
}

static const char *quoted(Token *t, int enc, char quote) {
    int off = enc == ORDINARY ? 0 : enc == UTF8 ? 2 : 1;
    if (t->len < off + 2 || t->text[off] != quote || t->text[t->len - 1] != quote)
        error_tok(t, "malformed quoted literal");
    return t->text + off + 1;
}

static bool valid_scalar(uint32_t cp) {
    return cp <= 0x10ffff && !(cp >= 0xd800 && cp <= 0xdfff);
}

static uint32_t utf8(Token *t, const char **cursor, const char *end) {
    const char *p = *cursor;
    unsigned first = (unsigned char)*p++;
    int extra;
    if (first >= 0xc2 && first <= 0xdf)
        extra = 1;
    else if (first >= 0xe0 && first <= 0xef)
        extra = 2;
    else if (first >= 0xf0 && first <= 0xf4)
        extra = 3;
    else
        error_tok(t, "invalid UTF-8 leading byte");

    uint32_t cp = first & (0x3f >> extra);
    for (int i = 0; i < extra; i++) {
        if (p == end || (*p & 0xc0) != 0x80)
            error_tok(t, "invalid UTF-8 continuation byte");
        cp = (cp << 6) | (*p++ & 0x3f);
    }
    if (!valid_scalar(cp) || (extra == 2 && cp < 0x800) || (extra == 3 && cp < 0x10000))
        error_tok(t, "invalid UTF-8 code point");
    *cursor = p;
    return cp;
}

/* A numeric escape emits a single code unit, possibly an unpaired
   surrogate. A universal character name must be a Unicode scalar. */
static uint32_t escape(Token *t, const char **cursor, const char *end, bool *raw) {
    const char *p = *cursor;
    if (p == end)
        error_tok(t, "unfinished escape sequence");
    unsigned c = (unsigned char)*p++;
    uint32_t v;
    switch (c) {
    case '\'': case '"': case '?': case '\\': v = c; break;
    case 'a': v = 7; break;
    case 'b': v = 8; break;
    case 'f': v = 12; break;
    case 'n': v = 10; break;
    case 'r': v = 13; break;
    case 't': v = 9; break;
    case 'v': v = 11; break;
    case 'e': v = 27; break;
    case 'x':
        if (p == end || digit(*p) >= 16)
            error_tok(t, "expected hexadecimal digit after \\x");
        v = 0;
        while (p < end && digit(*p) < 16) {
            if (v > UINT32_MAX / 16)
                error_tok(t, "hexadecimal escape exceeds 32 bits");
            v = (v << 4) | digit(*p++);
        }
        *raw = true;
        break;
    case 'u': case 'U': {
        int n = c == 'u' ? 4 : 8;
        v = 0;
        for (int i = 0; i < n; i++) {
            if (p == end || digit(*p) >= 16)
                error_tok(t, "expected %d hexadecimal digits in universal character name", n);
            v = (v << 4) | digit(*p++);
        }
        if (!valid_scalar(v))
            error_tok(t, "invalid universal character name");
        if (v < 0xa0 && v != '$' && v != '@' && v != '`')
            error_tok(t, "universal character name specifies a basic or control character");
        break;
    }
    default:
        if (c >= '0' && c <= '7') {
            v = c - '0';
            for (int i = 0; i < 2 && p < end && digit(*p) < 8; i++)
                v = (v << 3) | digit(*p++);
            *raw = true;
        } else {
            warn_tok(t, "unknown escape sequence '\\%c'", c);
            v = c;
        }
        break;
    }
    *cursor = p;
    return v;
}

static void put_unit(unsigned char *dst, int width, uint32_t v) {
    for (int i = 0; i < width; i++) {
        dst[i] = v & 255;
        v >>= 8;
    }
}

/* Decode one source character into at most four destination bytes. */
static int read_unit(Token *t, const char **cursor, const char *end, int width,
                     unsigned char *dst) {
    uint32_t v = (unsigned char)**cursor;
    bool raw = false;
    if (v == '\\') {
        (*cursor)++;
        v = escape(t, cursor, end, &raw);
    } else if (width > 1 && v >= 128) {
        v = utf8(t, cursor, end);
    } else {
        (*cursor)++;
        raw = true;
    }

    if (raw) {
        if ((width == 1 && v > 255) || (width == 2 && v > 65535))
            error_tok(t, "escape sequence does not fit in a character");
    } else if (width == 1 && v >= 128) {
        int size = v < 0x800 ? 2 : v < 0x10000 ? 3 : 4;
        for (int i = size - 1; i > 0; i--) {
            dst[i] = 0x80 | (v & 63);
            v >>= 6;
        }
        dst[0] = (size == 2 ? 0xc0 : size == 3 ? 0xe0 : 0xf0) | v;
        return size;
    } else if (width == 2 && v > 65535) {
        v -= 65536;
        put_unit(dst, 2, 0xd800 | (v >> 10));
        put_unit(dst + 2, 2, 0xdc00 | (v & 1023));
        return 4;
    }
    put_unit(dst, width, v);
    return width;
}

static void character(Token *t, Number *out, bool pp) {
    int enc = prefix(t);
    int width = unit_size(enc);
    const char *p = quoted(t, enc, '\'');
    const char *end = t->text + t->len - 1;
    if (p == end)
        error_tok(t, "empty character constant");

    unsigned char unit[4];
    int n = read_unit(t, &p, end, width, unit);
    if (enc == WIDE && width == 2 && n == 4 && p == end) {
        /* GCC retains the low surrogate in this implementation-defined
           case. A wide string instead preserves the complete pair. */
        warn_tok(t, "wide character does not fit in a single UTF-16 code unit");
        unit[0] = unit[2];
        unit[1] = unit[3];
        n = width;
    }
    if (enc != ORDINARY && (n != width || p != end))
        error_tok(t, "character constant requires more than one code unit");

    if (enc == ORDINARY && (n != 1 || p != end)) {
        /* Conventional multi-character constants pack the first byte into
           the most significant position, retaining at most four bytes. */
        warn_tok(t, "multi-character constant");
        uint32_t bits = 0;
        for (;;) {
            for (int i = 0; i < n; i++)
                bits = (bits << 8) | unit[i];
            if (p == end)
                break;
            n = read_unit(t, &p, end, width, unit);
        }
        out->i = (int32_t)bits;
        out->kind = LIT_INT;
        return;
    }
    uint32_t value = 0;
    for (int i = width; i > 0; i--)
        value = (value << 8) | unit[i - 1];
    if (enc == UTF8 || width == 2 || enc == UTF32) {
        out->kind = enc == UTF8 ? LIT_UCHAR : width == 2 ? LIT_USHORT : LIT_UINT;
        out->i = value;
    } else if (enc == ORDINARY && opt.unsigned_char) {
        /* The expression type remains int. In #if, GCC treats a single
           byte as uintmax_t when plain char is unsigned. */
        out->kind = pp ? LIT_UINT : LIT_INT;
        out->i = value;
    } else {
        out->kind = !pp && enc != ORDINARY && ilp32() ? LIT_LONG : LIT_INT;
        out->i = enc == ORDINARY ? (int8_t)value : (int32_t)value;
    }
}

void decode_number(Token *t, Number *out) {
    if (t->kind == TK_CHAR)
        character(t, out, false);
    else
        numeric(t, out, false);
}

void decode_pp_number(Token *t, Number *out) {
    if (t->kind == TK_CHAR) {
        character(t, out, true);
        out->kind = out->kind == LIT_INT ? LIT_LLONG : LIT_ULLONG;
    } else {
        numeric(t, out, true);
    }
}

Token *decode_string(Token *t, StringLit *out) {
    int enc = ORDINARY;
    Token *next = t;
    size_t cap = 1;
    while (next->kind == TK_STR) {
        int part = prefix(next);
        if (part != ORDINARY) {
            if (enc != ORDINARY && enc != part)
                error_tok(next, "incompatible prefixes on adjacent string literals");
            enc = part;
        }
        cap += (size_t)next->len - 2;
        next++;
    }

    int width = unit_size(enc);
    unsigned char *data = alloc(cap * width);
    unsigned char *dst = data;
    for (; t != next; t++) {
        const char *p = quoted(t, prefix(t), '"');
        const char *end = t->text + t->len - 1;
        if (width == 1 && !memchr(p, '\\', (size_t)(end - p))) {
            memcpy(dst, p, (size_t)(end - p));
            dst += end - p;
        } else {
            while (p < end)
                dst += read_unit(t, &p, end, width, dst);
        }
    }
    put_unit(dst, width, 0);
    out->data = data;
    out->len = (size_t)(dst - data) / width + 1;
    out->width = width;
    out->is_unsigned = width == 2 || enc == UTF32;
    return next;
}
