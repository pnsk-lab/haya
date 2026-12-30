#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int calls;
static long values[] = { 7, -20, 1234 };

static long *next_slot(void)
{
    return values + calls++;
}

int main(void)
{
    CHECK((*next_slot() *= 6) == 42);
    CHECK(calls == 1 && values[0] == 42);
    CHECK((*next_slot())++ == -20);
    CHECK(calls == 2 && values[1] == -19);
    CHECK(--*next_slot() == 1233);
    CHECK(calls == 3 && values[2] == 1233);

    long *p = values;
    CHECK(*p++ == 42);
    CHECK(*++p == 1233);
    CHECK((*--p -= 2) == -21);
    CHECK((*p /= 2) == -10);
    CHECK((*p %= 3) == -1);
    CHECK((*p += 9) == 8);
    CHECK((*p <<= 35) == (1L << 38));
    CHECK((*p >>= 32) == 64);
    CHECK((*p |= 10) == 74);
    CHECK((*p ^= 15) == 69);
    CHECK((*p &= 7) == 5);
    CHECK(values[1] == 5);

    unsigned char bytes[] = { 255, 0 };
    int i = 0;
    CHECK((bytes[i++] += 3) == 2);
    CHECK(i == 1 && bytes[0] == 2);
    CHECK(bytes[i]-- == 0);
    CHECK(bytes[1] == 255);
    return 0;
}
