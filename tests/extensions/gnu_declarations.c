#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
#define SAME(A, B) _Static_assert(__builtin_types_compatible_p(A, B), #A " and " #B)

typedef int __attribute__((mode(QI))) Byte;
typedef unsigned int Half __attribute__((__mode__(__HI__)));
typedef long Single __attribute__((mode(SI)));
typedef unsigned int Double __attribute__((mode(DI)));
typedef int Word __attribute__((mode(__word__)));
typedef const unsigned int ConstByte __attribute__((mode(byte)));
enum Code { LOW = -128, HIGH = 127 } __attribute__((mode(byte)));
struct Pair { unsigned x __attribute__((mode(QI))); unsigned char y; };

SAME(Byte, signed char);
SAME(Half, unsigned short);
SAME(Single, int);
SAME(Double, unsigned long);
SAME(Word, long);
SAME(ConstByte *, const unsigned char *);
SAME(enum Code, signed char);
_Static_assert(sizeof(struct Pair) == 2, "mode on a field");

struct AlignedTail { int n; void *items[] __attribute__((aligned(32))); };
struct PackedTail { char tag; long items[]; } __attribute__((packed));
_Static_assert(__alignof__(((struct AlignedTail *)0)->items) == 32, "aligned flexible array");
_Static_assert(__alignof__(((struct PackedTail *)0)->items) == 1, "packed flexible array");

volatile int counter __asm__("decl_" "count")
    __attribute__((__section__(".data." "counter"))) = 0;
extern volatile int observed __asm__("decl_count");

static int increment(int n)
{
    return n + 1;
}

static int apply(int (__attribute__((unused)) *fn)(int), int n)
{
    return fn(n);
}

int main(void)
{
    /* The new name only enters scope after its initializer. */
    int n = 3;
    {
        __auto_type n = n + ++counter;
        CHECK(n == 4 && observed == 1);
    }
    CHECK(n == 3);
    const int c = 9;
    __auto_type value = c;
    value++;
    const __auto_type pointer = &c;
    SAME(__typeof__(&pointer), const int *const *);
    __auto_type fn = increment;
    SAME(__typeof__(fn), int (*)(int));
    CHECK(apply(fn, value) == 11);

    _Atomic int atomic = 4;
    __typeof_unqual__(atomic) plain = 5;
    SAME(__typeof__(&plain), int *);
    __typeof_unqual(const int *const) p = 0;
    p = &c;
    SAME(__typeof__(&p), const int **);
    CHECK(*p == 9);

    int rows[2][n];
    restrict __auto_type first = rows;
    CHECK(sizeof *first == 3 * sizeof(int));
    __typeof_unqual__(*(int (*)[n++])rows) copy;
    CHECK(sizeof copy == 3 * sizeof(int) && n == 4);
    __auto_type pair = (struct Pair){ .x = 20, .y = 22 };
    CHECK(pair.x + pair.y == 42);
    return 0;
}
