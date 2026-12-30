/* The target data model applies to both .code16gcc and .code32.
   No target library or system headers are needed for these checks. */
#define CHECK(x) _Static_assert((x), #x)
#define IS(x, type) __builtin_types_compatible_p(__typeof__(x), type)
#define OFF(t, m) __builtin_offsetof(t, m)

typedef unsigned long long u64;
typedef int (*callback)(void *);
struct trailer {
    char marker;
    double d;
    long long count;
    long double extended;
};
struct bits {
    char lead[5];
    u64 value : 40;
    char tail;
};
struct crossing {
    char lead;
    u64 value : 57;
    char tail;
};
struct __attribute__((packed)) packed {
    char lead;
    long long count;
    long double extended;
};
struct padded {
    char lead;
    u64 : 0;
    char tail;
};
struct atomic_pair {
    char lead;
    _Atomic long long counter;
};
extern long long standalone;
extern struct trailer record;
extern struct packed tight;
typedef long long annotated __attribute__((aligned(4)));
typedef long long raised __attribute__((aligned(8)));
typedef u64 tiny __attribute__((aligned(1)));
typedef u64 wide __attribute__((aligned(16)));
struct natural_unit { tiny x : 32; char tail; };
struct forced_unit { char lead; wide x : 1; char tail; };
struct whole_unit { char lead; wide x : 8; char tail; };

CHECK(sizeof(int) == 4 && sizeof(long long) == 8);
CHECK(sizeof(callback) == sizeof(void *));
CHECK(sizeof(long ****) == sizeof(void *));
CHECK(sizeof(int (*)[5]) == sizeof(void *));
CHECK(sizeof(_Complex long double) == 2 * sizeof(long double));
CHECK(sizeof(struct packed) == 9 + sizeof(long double));
CHECK(OFF(struct packed, count) == 1);
CHECK(__alignof__(tight.count) == 1);
CHECK(__alignof__(standalone) == 8);
CHECK(__alignof__(annotated) == 4);
CHECK(__alignof__(const annotated) == 4);
CHECK(_Alignof(raised) == 8);
CHECK(__alignof__(long long[3]) == 8);
CHECK(__alignof__(double _Complex) == 8);
CHECK(__alignof__(_Complex float) == 4);
CHECK(_Alignof(struct natural_unit) == 4);
CHECK(OFF(struct forced_unit, tail) == 17);
CHECK(OFF(struct whole_unit, tail) == 2);
CHECK(OFF(struct atomic_pair, counter) == 8);
CHECK(0xffffffffffffffffULL / 0x100000001ULL == 0xffffffffULL);
CHECK(IS((long long)1 + (unsigned int)1, long long));
CHECK(IS(sizeof(record), __SIZE_TYPE__));
CHECK(IS(_Alignof(struct trailer), __SIZE_TYPE__));
CHECK(IS(__alignof__(record.extended), __SIZE_TYPE__));
CHECK(IS(OFF(struct trailer, d), __SIZE_TYPE__));
CHECK(IS((long *)0 - (long *)0, __PTRDIFF_TYPE__));

#ifdef __ILP32__
struct field_ranks {
    unsigned long full : 32;
    unsigned long long half : 32;
    unsigned long short_value : 16;
};
extern struct field_ranks ranks;
CHECK(_Generic(+ranks.full, unsigned long: 1, default: 0));
CHECK(_Generic(ranks.half, unsigned int: 1, default: 0));
CHECK(_Generic(ranks.short_value, unsigned short: 1, default: 0));
extern long long four __attribute__((aligned(4)));
CHECK(__alignof__(four) == 4);
CHECK(sizeof(void *) == 4 && _Alignof(void *) == 4);
CHECK(sizeof(long) == 4 && _Alignof(long) == 4);
CHECK(sizeof(long double) == 12 && _Alignof(long double) == 4);
CHECK(_Alignof(long long) == 4 && _Alignof(double) == 4);
CHECK(_Alignof(const long long[3]) == 4);
CHECK(_Alignof(_Complex double) == 4);
CHECK(_Alignof(struct trailer) == 4 && sizeof(struct trailer) == 32);
CHECK(OFF(struct trailer, d) == 4 && OFF(struct trailer, count) == 12);
CHECK(OFF(struct trailer, extended) == 20);
CHECK(__alignof__(record.d) == 4 && __alignof__(record.count) == 4);
CHECK(OFF(struct bits, tail) == 10 && sizeof(struct bits) == 12);
CHECK(OFF(struct crossing, tail) == 12 && sizeof(struct crossing) == 16);
CHECK(OFF(struct padded, tail) == 4);
CHECK(IS(sizeof 0, unsigned int));
CHECK(IS((int *)0 - (int *)0, int));
CHECK(IS(0U + 0L, unsigned long));
CHECK(IS(0UL + 0LL, long long));
CHECK(0xffffffffUL + 1 == 0);
CHECK(((unsigned long)0x100000002ULL) == 2);
CHECK((int *)32 - (int *)48 == -4);
CHECK((char *)32 + 0x100000001ULL == (char *)33);
CHECK((u64)(unsigned)(void *)0x80000000u == 0x80000000ULL);
#else
CHECK(sizeof(void *) == 8 && _Alignof(void *) == 8);
CHECK(sizeof(long) == 8 && _Alignof(long) == 8);
CHECK(sizeof(long double) == 16 && _Alignof(long double) == 16);
CHECK(_Alignof(long long) == 8 && _Alignof(double) == 8);
CHECK(_Alignof(struct trailer) == 16 && sizeof(struct trailer) == 48);
CHECK(OFF(struct bits, tail) == 13 && sizeof(struct bits) == 16);
CHECK(OFF(struct crossing, tail) == 16 && sizeof(struct crossing) == 24);
CHECK(OFF(struct padded, tail) == 8);
CHECK(IS(0U + 0L, long));
CHECK(IS(0UL + 0LL, unsigned long long));
#endif

int size_types(int n) {
    long v[n];
    CHECK(IS(sizeof v, __SIZE_TYPE__));
    CHECK(IS(&v[n] - &v[0], __PTRDIFF_TYPE__));
    return sizeof v;
}
