#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int large(long long x)
{
    switch (x) {
    case -4294967297LL: return 1;
    case -1:            return 2;
    case 0:             return 3;
    default:            return 4;
    case 4294967295LL:  return 5;
    case 8589934591LL:  return 6;
    }
}

static int high(unsigned long x)
{
    switch (x) {
    case 0x8000000000000000UL: return 7;
    case 0xffffffffffffffffUL: return 8;
    }
    return 9;
}

int main(void)
{
    CHECK(large(-4294967297LL) == 1);
    CHECK(large(-1) == 2 && large(0) == 3 && large(7) == 4);
    CHECK(large(4294967295LL) == 5 && large(8589934591LL) == 6);
    CHECK(high(1UL << 63) == 7 && high(~0UL) == 8 && high(0) == 9);

    int total = 0, evaluations = 0;
    for (int i = 0; i < 7; ++i) {
        switch (evaluations++) {
        case 0:
        case 1:
            total += 3;
            /* fall through */
        case 2:
            total += 1;
            break;
        case 3:
            continue;
        case 4:
            switch (i) {
            case 4: total += 5; break;
            default: return __LINE__;
            }
            break;
        default:
            total -= 1;
        }
        total += 10;
    }
    CHECK(evaluations == 7);
    CHECK(total == 72);
    return 0;
}
