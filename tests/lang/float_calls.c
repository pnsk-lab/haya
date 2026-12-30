#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static double weighted(double a, float b, double c, float d, double e,
                       float f, double g, float h, double i, float j)
{
    return a + b*2 + c*3 + d*4 + e*5 + f*6 + g*7 + h*8 + i*9 + j*10;
}

static double mixed(int a, double b, int c, double d, int e, double f,
                    int g, double h, int i, double j, int k, double l,
                    int m, double n, int o, double p, double q)
{
    return (a + c + e + g + i + k + m + o) * 100.0
         + (b + d + f + h + j + l + n + p + q);
}

struct Pair { double value; int scale; };

static struct Pair twist(struct Pair p)
{
    p.value *= p.scale;
    ++p.scale;
    return p;
}

int main(void)
{
    CHECK(weighted(1, 2, 3, 4, 5, 6, 7, 8, 9, 10) == 385.0);
    CHECK(mixed(1, .5, 2, 1., 3, 1.5, 4, 2., 5, 2.5, 6, 3.,
                7, 3.5, 8, 4., 4.5) == 3622.5);
    struct Pair p = { 1.25, 4 };
    struct Pair q = twist(twist(p));
    CHECK(q.value == 25.0 && q.scale == 6);
    CHECK(p.value == 1.25 && p.scale == 4);
    return 0;
}
