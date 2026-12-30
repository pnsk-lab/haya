/* Exercise PIC with a second translation unit and no userspace relocation
   loader. All global addresses below are materialized at run time. */
#if !defined(__PIC__) || !defined(_SOFT_FLOAT) || !defined(__i386__)
#error Expected 32-bit soft-float PIC
#endif

#define CHECK(e) do { if (!(e)) return __LINE__; } while (0)
typedef unsigned long long U64;
typedef long long I64;
struct Record {
    unsigned count;
    int field[3];
};

extern int external;
extern int adjust(int x, int y, int z);
extern int hidden(int) __attribute__((visibility("hidden")));

static struct Record data = {3, {13, 27, 39}};
static volatile U64 wide = 0x123456789abcdef0ULL;
static volatile U64 carry = 0x100000000ULL;
static volatile U64 limit = 0xffffffffffffffffULL;
static volatile I64 low = -0x7fffffffffffffffLL - 1;
static volatile I64 high = 0x7fffffffffffffffLL;

static int at(unsigned i) {
    return data.field[i] + external;
}

static int jump(int i) {
    void *volatile target = i ? &&yes : &&no;
    goto *target;
yes:
    return 1;
no:
    return 0;
}

int main(void) {
    CHECK(at(1) == 34 && data.count == 3);
    CHECK(adjust(1, 2, 3) == 130);
    int (*volatile call)(int, int, int) = adjust;
    CHECK(call(4, 5, 6) == 463);
    CHECK(hidden(5) == 12);
    int *p;
    __asm__ volatile("movl %1, %0" : "=r"(p) : "g"(&external));
    CHECK(p == &external);
    __asm__ volatile("incl %0" : "+m"(external) : : "cc");
    CHECK(external == 8 && *p == 8);
    data.field[1] += external;
    CHECK(at(1) == 43);
    const char *volatile text = "i386 PIC";
    CHECK(text[4] == ' ' && text[7] == 'C');
    CHECK(jump(0) == 0 && jump(1) == 1);
    U64 u;
    I64 s;
    CHECK(!__builtin_add_overflow(wide, carry, &u) && u == 0x123456799abcdef0ULL);
    CHECK(__builtin_add_overflow(limit, carry, &u) && u == 0xffffffffULL);
    CHECK(__builtin_sub_overflow(carry, limit, &u) && u == 0x100000001ULL);
    CHECK(!__builtin_sub_overflow(limit, carry, &u) && u == 0xfffffffeffffffffULL);
    CHECK(__builtin_add_overflow(high, high, &s) && s == -2);
    CHECK(__builtin_sub_overflow(low, high, &s) && s == 1);
    CHECK(!__builtin_add_overflow(high, low, &s) && s == -1);
    CHECK(__builtin_add_overflow_p(limit, carry, (U64)0));
    CHECK(!__builtin_sub_overflow_p(high, high, (I64)0));
    return 0;
}
