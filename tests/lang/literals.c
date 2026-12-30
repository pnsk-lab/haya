#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

int main(void)
{
    CHECK(017 == 15 && 0X1f == 31 && 0xabcd == 43981);
    CHECK(sizeof(2147483647) == 4);
    CHECK(sizeof(2147483648) == 8);
    CHECK(sizeof(0xffffffff) == 4);
    CHECK(0xffffffff > 0);
    CHECK(sizeof(0x100000000) == 8);
    CHECK(sizeof(4294967295u) == 4);
    CHECK(sizeof(4294967296U) == 8);
    CHECK(sizeof(0123lU) == 8 && 0123lU == 83);
    CHECK(0xffffffffffffffffull + 1ULL == 0);
    CHECK(18446744073709551615LLU / 10 == 1844674407370955161ULL);
    CHECK(-9223372036854775807LL - 1 < -9223372036854775807LL);
    CHECK(sizeof('a') == sizeof(int));
    CHECK('\x41' == 'A' && '\101' == 'A');
    CHECK('\n' == 10 && '\t' == 9 && '\r' == 13);
    CHECK('\a' == 7 && '\b' == 8 && '\f' == 12 && '\v' == 11);
    CHECK('\'' == 39 && '\"' == 34 && '\\' == 92 && '\?' == 63);
    return 0;
}
