/*
 * A finite multiply-add has two 64-bit significands in its product and
 * one in its addend. Align them with a common binary point at bit 192,
 * leaving room for a carry and exact cancellation. When the exponents
 * are far apart, a sticky bit suffices in place of discarded low bits.
 */
static uint32_t word_at(const uint32_t *v, int pos) {
    int i = pos / 32;
    if (i >= 7) return 0;
    uint64_t high = i == 6 ? 0 : v[i + 1];
    return (v[i] | (high << 32)) >> (pos % 32);
}

static int discarded(const uint32_t *v, int bits) {
    for (int i = 0; i < 7 && bits > 0; ++i, bits -= 32)
        if (bits >= 32 ? v[i] : v[i] << (32 - bits)) return 1;
    return 0;
}

static void align_words(uint32_t *v, int bits) {
    if (!bits) return;
    int sticky = discarded(v, bits);
    for (int i = 0; i < 7; ++i) v[i] = word_at(v, bits + 32 * i);
    v[0] |= sticky;
}

static Real fused(Real x, Real y, Real z, int precision, int min_exp) {
    if (!isfinite(x) || !isfinite(y) || !x || !y) return x * y + z;
    if (!isfinite(z)) return z;
    int ex, ey, ez;
    Extended a = {frexpl(fabsl(x), &ex)};
    Extended b = {frexpl(fabsl(y), &ey)};
    Extended c = {frexpl(fabsl(z), &ez)};
    int ep = ex + ey;
    int exponent = !z || ep > ez ? ep : ez;
    uint32_t product[7] = {0}, addend[7] = {0};
    for (int i = 0; i < 2; ++i) {
        uint64_t m = (uint32_t)(a.rep.mant >> (i * 32));
        uint64_t carry = 0;
        for (int j = 0; j < 2; ++j) {
            uint64_t n = (uint32_t)(b.rep.mant >> (j * 32));
            uint64_t t = m * n + product[i + j + 2] + carry;
            product[i + j + 2] = t;
            carry = t >> 32;
        }
        product[i + 4] = carry;
    }
    addend[4] = c.rep.mant;
    addend[5] = c.rep.mant >> 32;
    align_words(product, exponent - ep);
    if (z) align_words(addend, exponent - ez);

    int negative = (x < 0) != (y < 0);
    int subtract = negative != (z < 0);
    uint32_t *u = product, *v = addend;
    if (subtract) {
        int i = 6;
        while (i >= 0 && u[i] == v[i]) --i;
        if (i < 0) return 0;
        if (u[i] < v[i]) { u = addend; v = product; negative = !negative; }
    }
    uint64_t carry = subtract;
    for (int i = 0; i < 7; ++i) {
        uint64_t t = carry + u[i] + (subtract ? ~v[i] : v[i]);
        u[i] = t;
        carry = t >> 32;
    }
    /* Include subnormal rounding in the precision cut, then round to
     * nearest with halfway cases going to the even significand. */
    int top = 6;
    while (!u[top]) --top;
    int bits = (top + 1) * 32 - __builtin_clz(u[top]);
    int unit = exponent - 192;
    int cut = (bits + unit < min_exp ? min_exp - unit : bits) - precision;
    uint64_t sig = word_at(u, cut) | ((uint64_t)word_at(u, cut + 32) << 32);
    if (cut > 0 && (word_at(u, cut - 1) & 1) && ((sig & 1) || discarded(u, cut - 1))) {
        if (!++sig) { sig = 1UL << 63; ++cut; }
    }
    Real result = scalbnl((Real)sig, unit + cut);
    return negative ? -result : result;
}

float fmaf(float x, float y, float z) {
    return narrow32(fused(x, y, z, FLT_MANT_DIG, FLT_MIN_EXP));
}
double fma(double x, double y, double z) {
    return narrow64(fused(x, y, z, DBL_MANT_DIG, DBL_MIN_EXP));
}
Real fmal(Real x, Real y, Real z) {
    return fused(x, y, z, LDBL_MANT_DIG, LDBL_MIN_EXP);
}
