/* A transparent union accepts its members at a call boundary.
   An explicit cast also works with an ordinary union. */
typedef union {
    int *numbers;
    long *totals;
    const unsigned char *bytes;
} Input __attribute__((__transparent_union__));

union Bits {
    unsigned long long value;
    struct { unsigned low, high; } parts;
    double real;
    int *pointer;
};

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

static int slot = 29;
static union Bits global = (union Bits)0x123456789abcdef0ULL;
static union Bits address = (union Bits)&slot;
static unsigned long long selected = ((union Bits)0x1122334455667788ULL).value;

static long read_input(Input input, int kind) {
    if (kind == 1) return *input.totals;
    if (kind == 2) return *input.bytes;
    return input.numbers ? *input.numbers : -1;
}

static inline __attribute__((always_inline)) int first(Input input) {
    return input.numbers[0];
}

static int stack(long a, long b, long c, long d, long e, long f, Input last) {
    return (int)(a + b + c + d + e + f) + *last.numbers;
}

int main(void) {
    int values[] = { 7, 11 };
    const unsigned char data[] = { 253 };
    long total = 10000000001L;
    Input original = { .numbers = values };
    long (*call)(Input, int) = read_input;
    CHECK(call(original, 0) == 7);
    CHECK(call(&total, 1) == total);
    CHECK(call(data, 2) == 253);
    CHECK(read_input(0, 0) == -1);
    CHECK(read_input((void *)0, 0) == -1);
    CHECK(read_input((void *)values, 0) == 7);
    CHECK(stack(1, 2, 3, 4, 5, 6, values + 1) == 32);
    int i = 0;
    CHECK(first(&values[i++]) == 7 && i == 1);

    CHECK(global.parts.low == 0x9abcdef0u);
    CHECK(global.parts.high == 0x12345678u);
    CHECK(*address.pointer == 29);
    CHECK(selected == 0x1122334455667788ULL);
    unsigned long long bits = 0x100000003ULL;
    union Bits local = (union Bits)bits++;
    CHECK(local.parts.high == 1 && local.parts.low == 3);
    CHECK(bits == 0x100000004ULL);
    CHECK(((union Bits)1.5).real == 1.5);
    return 0;
}
