#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static _Bool truth(_Bool value)
{
    return value;
}

int main(void)
{
    int x = 0;
    int *p = &x;
    _Bool b = 256;
    CHECK(sizeof b == 1);
    CHECK(b == 1);
    CHECK((b = -1024) == 1);
    CHECK((b = 0) == 0);
    CHECK((_Bool)p == 1);
    CHECK((_Bool)(int *)0 == 0);
    CHECK(truth(-8) == 1 && truth(0) == 0);
    CHECK(truth(1UL << 48) == 1);
    CHECK((!!p) == 1 && (!x) == 1);
    CHECK((!x + !x) == 2);
    CHECK((x || 77) == 1 && (p && -7) == 1);
    CHECK(sizeof(x < 3) == sizeof(int));
    CHECK(sizeof(!b) == sizeof(int));
    CHECK(sizeof(b && b) == sizeof(int));
    return 0;
}
