#ifndef HAYA_LITERALS_H
#define HAYA_LITERALS_H

#include "base.h"

typedef enum {
    LIT_INT, LIT_UINT, LIT_LONG, LIT_ULONG, LIT_LLONG, LIT_ULLONG,
    LIT_UCHAR, LIT_USHORT, /* u8'x', u'x' */
    LIT_FLOAT, LIT_DOUBLE, LIT_LDOUBLE
} LitKind;

typedef struct {
    LitKind kind;
    uint64_t i;    /* integer, sign-extended for negative character constants */
    long double f; /* floating, rounded to the literal's precision */
} Number;

typedef struct {
    unsigned char *data; /* little-endian, NUL terminated */
    size_t len;          /* code units INCLUDING terminator, also for embedded NUL */
    int width;           /* bytes per unit: 1 char, 2 ushort, 4 int or uint */
    bool is_unsigned;    /* u/U or short wide prefix */
} StringLit;

/* One TK_NUM or TK_CHAR token. */
void decode_number(Token *t, Number *out);

/* Same, using the preprocessor's intmax_t and uintmax_t rules. */
void decode_pp_number(Token *t, Number *out);

/* All adjacent TK_STR tokens. Returns the first token after the sequence. */
Token *decode_string(Token *t, StringLit *out);

#endif
