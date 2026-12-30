#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

/* Ties must round to an even low bit. Going through an intermediate
   wider type can lose the decisive final digit just beyond a tie. */
static const float sf[] = {
    1.000000059604644775390625f,
    1.0000000596046447753906250000001f,
    0x1.000003p0f,
    1.401298464324817e-45f,
    3.4028234663852886e38f
};
static const double df[] = {
    1.00000000000000011102230246251565404236316680908203125,
    1.0000000000000001110223024625156540423631668090820312501,
    0x1.00000000000018p0,
    4.9406564584124654e-324,
    1.7976931348623157e308
};

int main(void)
{
    CHECK(sf[0] == 1 && sf[1] == 0x1.000002p0f && sf[2] == 0x1.000004p0f);
    CHECK(sf[3] == 0x1p-149f && sf[3] > 0);
    CHECK(sf[4] == 0x1.fffffep127f);
    CHECK(df[0] == 1 && df[1] == 0x1.0000000000001p0);
    CHECK(df[2] == 0x1.0000000000002p0);
    CHECK(df[3] == 0x1p-1074 && df[3] > 0);
    CHECK(df[4] == 0x1.fffffffffffffp1023);
    CHECK(0x1.0000000000000001p0L == 1);
    CHECK(0x1.0000000000000001001p0L == 0x1.0000000000000002p0L);
    CHECK(3.64519953188247460253e-4951L == 0x1p-16445L);
    CHECK(1.18973149535723176502e4932L == 0x1.fffffffffffffffep16383L);
    CHECK(09.5 == 9.5 && 01e1 == 10);
    return 0;
}
