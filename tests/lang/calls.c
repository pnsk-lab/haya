#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int plus(int a, int b) { return a + b; }

static long digits(int a, int b, int c, int d, int e, int f, int g, int h, int i)
{
    return a * 100000000L + b * 10000000L + c * 1000000L +
           d * 100000L + e * 10000L + f * 1000L + g * 100L + h * 10L + i;
}

static long folds(long a, int b, short c, signed char d, int e, int f,
                  short g, unsigned char h)
{
    return a + b + c + d + e + f + g + h;
}

static unsigned char narrow(long a) { return (unsigned char)a; }
static short small(int v) { return (short)-v; }

int main(void)
{
    CHECK(digits(1, 2, 3, 4, 5, 6, 7, 8, 9) == 123456789L);
    CHECK(digits(plus(2, 7), plus(4, 4), plus(3, 4), plus(2, 4),
                 plus(2, 3), plus(1, 3), plus(1, 2), plus(1, 1),
                 plus(1, 0)) == 987654321L);
    CHECK(folds(1L << 35, -1, -2, -3, -4, -5, -6, 255) ==
          (1L << 35) + 234);
    CHECK(narrow(0x12345678ffL) == 255);
    CHECK(small(16384) == -16384);
    CHECK(plus(narrow(-2), small(300)) == -46);
    return 0;
}
