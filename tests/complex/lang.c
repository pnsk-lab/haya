#include <complex.h>
#include <math.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
#define KIND(x) _Generic((x), float complex: 1, double complex: 2, long double complex: 3, default: 0)
typedef float complex F;
typedef _Complex double D;
typedef long double _Complex L;

_Static_assert(sizeof(F) == 8 && _Alignof(F) == 4, "float complex");
_Static_assert(sizeof(D) == 16 && _Alignof(D) == 8, "double complex");
_Static_assert(sizeof(L) == 32 && _Alignof(L) == 16, "long double complex");
_Static_assert(KIND(I) == 1 && KIND(I + 1) == 1 && KIND(I + 1.0) == 2, "rank");
_Static_assert(KIND(1 ? I : 2.0L) == 3, "conditional");

static D table[] = { 3.0 + 4.0 * I, CMPLX(1, -2), [3] = -I };
static const L folded = (2.0L - I) * (1.0L + 3.0L * I);
static const D signed_zero = CMPLX(-0.0, -0.0);

typedef D Aligned __attribute__((aligned(64)));
static Aligned sample = CMPLX(2, 3);
static D negate_aligned(void) { return -sample; }

int main(void) {
    volatile D input = table[0];
    D z = input, w = table[1];
    CHECK(__real__ z == 3 && __imag__ z == 4);
    CHECK(negate_aligned() == CMPLX(-2, -3));
    CHECK(folded == CMPLXL(5, 5) && table[2] == 0 && table[3] == -I);
    CHECK(signbit(__real__ signed_zero) && signbit(__imag__ signed_zero));
    double parts[2];
    memcpy(parts, &z, sizeof z);
    CHECK(parts[0] == 3 && parts[1] == 4);

    CHECK(z + w == CMPLX(4, 2) && z - w == CMPLX(2, 6));
    CHECK(z * w == CMPLX(11, -2) && z / w == CMPLX(-1, 2));
    CHECK(-z == CMPLX(-3, -4) && z != 3 && +z == z);
    CHECK(2 * z == z * 2.0f && 5 / w == CMPLX(1, 2));
    CHECK((double)w == 1 && (int)z == 3 && (F)(L)z == CMPLXF(3, 4));
    D real = -2.5;
    CHECK(__real__ real == -2.5 && __imag__ real == 0);
    F pure = CMPLXF(0, -7);
    CHECK((_Bool)pure && !(_Bool)table[2] && !table[2]);
    CHECK((pure && z) && (table[2] || pure) && (pure ? w : z) == w);
    CHECK((table[2] ? z : 3.0L) == 3);
    D nan = CMPLX(0.0, NAN);
    CHECK(nan != nan && nan && !isnan((double)nan));

    D a[2] = { z, w };
    int k = 0;
    CHECK((a[k++] += w) == CMPLX(4, 2));
    CHECK(k == 1 && a[0] == CMPLX(4, 2));
    CHECK((a[0] -= w) == z && (a[0] *= w) == CMPLX(11, -2));
    CHECK((a[0] /= w) == z && a[1] == w);
    double real_part = real;
    real_part += z;
    CHECK(real_part == 0.5);
    __real__ a[1] = -1;
    __imag__ a[1] += 5;
    CHECK(a[1] == CMPLX(-1, 3));
    return 0;
}
