#include <math.h>
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

int main(void)
{
    volatile double invalid = NAN;
    volatile double inf = INFINITY;
    volatile float negative_zero = -0.0f;
    CHECK(isnan(invalid) && !isfinite(invalid) && !isinf(invalid));
    CHECK(isinf(inf) && isinf(-inf) && !isfinite(inf));
    CHECK(!isnan(inf) && isfinite(1.25));
    double other = invalid;
    CHECK(invalid != other && !(invalid == other));
    CHECK(!(invalid < 1.0) && !(invalid > 1.0));
    CHECK(!(invalid <= 1.0) && !(invalid >= 1.0));
    CHECK(!(2.0 < invalid) && !(2.0 >= invalid));
    CHECK((_Bool)invalid && !(!invalid));
    CHECK(inf > 1.0 && -inf < -1.0);
    CHECK(signbit(negative_zero) && !signbit(0.0));
    CHECK(negative_zero == 0.0 && !negative_zero);
    return 0;
}
