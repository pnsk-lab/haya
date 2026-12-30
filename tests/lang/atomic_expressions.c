#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static _Atomic int counter = 8;

int main(void)
{
    CHECK(counter == 8);
    CHECK(counter++ == 8 && counter == 9);
    CHECK(--counter == 8);
    CHECK((counter += 13) == 21);
    CHECK((counter -= 4) == 17);
    CHECK((counter ^= 5) == 20);
    CHECK((counter |= 3) == 23);
    CHECK((counter &= 7) == 7);
    CHECK((counter = -12) == -12);
    CHECK(counter + 15L == 3L);
    _Atomic(unsigned long) wide = 1UL << 40;
    CHECK(wide++ == (1UL << 40));
    CHECK(wide == (1UL << 40) + 1);
    return 0;
}
