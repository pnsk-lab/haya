#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static long widen(signed char a, short b, int c, long d)
{
    return a + b + c + d;
}

static unsigned long extend(unsigned char a, unsigned short b,
                            unsigned int c, unsigned long d)
{
    return (unsigned long)a + b + c + d;
}

int main(void)
{
    unsigned char x = 250;
    unsigned short y = 60000;
    int neg = -2;
    unsigned u = 1;
    long l = -4;
    CHECK(sizeof(+x) == sizeof(int));
    CHECK(sizeof(~y) == sizeof(int));
    CHECK(x - 255 == -5);
    CHECK(y + y == 120000);
    CHECK((unsigned char)(x + 8) == 2);
    CHECK((unsigned short)neg == 65534);
    CHECK((unsigned long)neg == 0xfffffffffffffffeUL);
    CHECK((unsigned long)(unsigned)neg == 0xfffffffeUL);
    CHECK((unsigned char)0x12345678abcdef90UL == 0x90);
    CHECK(neg + u == 0xffffffffU);
    CHECK(l + u == -3);
    CHECK(neg * 3L == -6L);
    CHECK((1 ? neg : 0L) == -2L);
    CHECK(sizeof(0 ? y : x) == sizeof(int));
    CHECK(widen(-100, -20000, -30000, -40000L) == -90100L);
    CHECK(extend(255, 65535, 4294967295U, 1UL) == 4295033086UL);
    return 0;
}
