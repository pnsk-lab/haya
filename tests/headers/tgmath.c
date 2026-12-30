#include <tgmath.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)
#define TYPE(expr, type) _Generic((expr), type: 1, default: 0)

int main(void) {
    CHECK(TYPE(sqrt(4.0f), float));
    CHECK(TYPE(sqrt(4), double));
    CHECK(TYPE(pow(2.0f, 3), double));
    CHECK(TYPE(nexttoward(1.0f, 2.0L), float));
    CHECK(TYPE(fma(1, 2.0f, 3.0L), long double));
    float x = 3.0f;
    int n = 4;
    CHECK(hypot(x++, n++) == 5.0);
    CHECK(x == 4.0f && n == 5);
    CHECK(frexp(sqrt(x), &n) == 0.5f && n == 2);
    CHECK(fma(2.0f, 3.0f, 4.0f) == 10.0f);
    return 0;
}
