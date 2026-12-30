#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static const float weights[] = { .5f, -1.25F, 0x1.8p+1f };
static const double offset = 12.5e-1;

static double combine(float x, double y, int n)
{
    return x * n - y / 2;
}

int main(void)
{
    CHECK(sizeof 1.F == 4 && sizeof .5 == 8);
    CHECK(0x1.8p+1 == 3.0 && 0X1P-3 == .125);
    CHECK(125E-2 == offset && offset == 1.25);
    CHECK(weights[0] == 0.5 && weights[1] == -offset && weights[2] == 3);
    CHECK(combine(0.5f, 1.5, 4) == 1.25);

    float a = 3.5f;
    double b = -0.25;
    CHECK(a + b == 3.25 && a - b == 3.75);
    CHECK(a * b == -0.875 && a / b == -14.0);
    CHECK(a > b && a >= b && !(a < b) && !(a <= b));
    CHECK(a == 3.5 && b != 0 && -b == .25);
    CHECK(a++ == 3.5f && a == 4.5f);
    CHECK(--b == -1.25);
    CHECK((a *= -2.0) == -9.0f);
    CHECK((b /= 2.0f) == -0.625);
    CHECK((a ? 1.5f : b) == 1.5);
    CHECK(!0.0 && !(-0.0) && (_Bool)b == 1);
    CHECK((a && b) == 1 && (0.0 || b) == 1);
    return 0;
}
