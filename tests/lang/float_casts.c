#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static double from_unsigned(unsigned long n) { return n; }
static unsigned long to_unsigned(double d) { return (unsigned long)d; }
static float to_float(double d) { return (float)d; }
static long truncate_double(double d) { return (long)d; }

int main(void)
{
    int n = -123;
    unsigned u = 0xf0000001U;
    CHECK((float)n == -123.0f);
    CHECK((double)u == 4026531841.0);
    CHECK((unsigned)4026531841.875 == u);
    CHECK((int)-3.875 == -3 && (unsigned)4.5f == 4);
    CHECK((signed char)-75.125 == -75);
    CHECK((unsigned short)65535.875 == 65535);
    CHECK(truncate_double(-4294967296.75) == -4294967296L);
    CHECK(from_unsigned(0x8000000000000000UL) == 0x1p63);
    CHECK(from_unsigned(0xc000000000000000UL) == 0x1.8p63);
    CHECK(to_unsigned(0x1p63) == 0x8000000000000000UL);
    CHECK(to_unsigned(0x1.fffffffffffffp63) == 0xfffffffffffff800UL);
    CHECK(to_float(4096.25) == 4096.25f);
    CHECK((double)to_float(-0.125) == -0.125);
    CHECK((_Bool)0x1p-80 == 1 && (_Bool)0.0 == 0);
    return 0;
}
