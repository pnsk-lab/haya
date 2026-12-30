/* Exercise the constant evaluator independently of run-time wide arithmetic. */
typedef unsigned __int128 U;
typedef signed __int128 S;

#define W(hi, lo) (((U)(hi) << 64) | (U)(lo))
#define BIT(k) ((U)1 << (k))
#define A W(0xfedcba9876543210UL, 0x0123456789abcdefUL)
#define B W(0x3333333311111111UL, 0x7777777799999999UL)
#define ASSERT(e) _Static_assert((e), #e)

ASSERT(BIT(100));
ASSERT(__builtin_choose_expr(BIT(90), 7, 8) == 7);
ASSERT((_Bool)BIT(125) && !((U)0));
ASSERT((BIT(80) ? 7 : 8) == 7);
ASSERT((U)(S)-1 == ~(U)0);
ASSERT((S)~0UL > 0 && (S)(long)-1 < 0);
ASSERT((S)A < 0 && (S)B > 0 && A > B);
ASSERT((S)A < (S)B && (S)A <= (S)A && (S)B >= (S)A);
ASSERT((A ^ B) == ((A | B) & ~(A & B)));
ASSERT((unsigned short)A == 0xcdef);
ASSERT((A >> 64) == 0xfedcba9876543210UL);
ASSERT((A >> 31) == W(0x1fdb97530UL, 0xeca8642002468acfUL));
ASSERT(((S)A >> 127) == -1);
ASSERT(((S)A >> 64) == (long)0xfedcba9876543210UL);
ASSERT((U)-1 + 1 == 0);
ASSERT(A + B == W(0x320fedcb87654321UL, 0x789abcdf23456788UL));
ASSERT(B - A == W(0x3456789a9abcdf01UL, 0x765432100fedcbaaUL));
ASSERT(A * B == W(0xed7dfd6bf0390a63UL, 0xcd682503e098ead7UL));
ASSERT(A / B == 4);
ASSERT(A % B == W(0x320fedcc320fedcaUL, 0x234567892345678bUL));
ASSERT(A / 0x9876543211UL == W(0x1abf0b7UL, 0x672705fcebc491b2UL));
ASSERT(A % 0x9876543211UL == 0x37a2c15d1dUL);
ASSERT(-(S)(A >> 1) / (S)B == -2);
ASSERT((U)(-(S)(A >> 1) % (S)B) == W(0xe6f80919e6f8091aUL, 0xee5d4c3b6e5d4c3bUL));
ASSERT((U)0x1.fffffffffffffffep127L == W(~0UL, 0));

static const union { U n; unsigned long words[2]; } value = { .n = A * B };
static const unsigned long min_high = (unsigned long)((U)(S)-0x1p127L >> 64);

/* One integer above or below a halfway case. Rounding to extended
   precision first would erase the deciding bit for binary32 and binary64. */
static const float f = (float)(BIT(100) + BIT(76) + 1);
static const double d = (double)(BIT(100) + BIT(47) + 1);
static const double lower = (double)(BIT(100) + BIT(47) - 1);
static const long double ld = (long double)(BIT(126) + BIT(62) + 1);

int main(void) {
    if (value.words[0] != 0xcd682503e098ead7UL) return __LINE__;
    if (value.words[1] != 0xed7dfd6bf0390a63UL) return __LINE__;
    if (min_high != 0x8000000000000000UL) return __LINE__;
    if (f != 0x1.000002p100f || d != 0x1.0000000000001p100) return __LINE__;
    if (lower != 0x1p100 || ld != 0x1.0000000000000002p126L) return __LINE__;
    return 0;
}
