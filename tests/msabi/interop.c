/* Compile each half with a different compiler. The object ABI remains
   ELF LP64 even though the functions use Microsoft's x64 call convention. */
#define MS __attribute__((ms_abi))
#define SV __attribute__((sysv_abi))
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
typedef struct { unsigned char a, b, c; } Triple;
typedef struct { float f; } Small;
typedef union { double f; unsigned long n; } Word;
typedef struct { long a[7]; } Large;
typedef long (MS *Handler)(long, long, long, long, long, long);
typedef long Prototype(long, long, long, long, long, long);
typedef __int128 Wide;

typedef struct {
    Prototype MS *handler;
    long __attribute__((noreturn)) (MS *exit)(int);
} Callbacks;

_Static_assert(__builtin_types_compatible_p(Handler, long (__attribute__((__ms_abi__)) *)(long,
               long,long,long,long,long)), "MS function pointer");
_Static_assert(!__builtin_types_compatible_p(Handler, Prototype *), "different ABI");
_Static_assert(__builtin_types_compatible_p(Prototype *, long (SV *)(long,long,long,long,long,long)),
               "SysV default");

MS long sum(long, long, long, long, long, long);
long (MS *factory(long))(long, long, long, long, long, long);
long MS (SV *native_factory(long))(long);
_Static_assert(__builtin_types_compatible_p(__typeof__(factory), Handler(long)),
               "SysV factory returning an MS callback");
MS long mixed(long, float, double, short, float, double, unsigned char, signed char);
MS Triple triple(Triple, Small, Word, Triple, long);
MS Small small(Small, Small);
MS Word word(Word, long);
MS Large transform(Large, char, long, double, Large, Triple);
MS Wide wide(Wide, Wide);
MS long double ld(long double, long);
MS _Complex float cf(_Complex float);
MS _Complex double cd(_Complex double);
MS long variable(long, ...);
MS long records(int, ...);
MS long pick(int, int, float, int, double, ...);
MS long invoke(Handler, int);
MS long touch(void);
MS long regs(long, long, long, long, long, long);
SV int preserved(void);
SV long clobber(long);
MS long reverse(long);

#ifdef ABI_CALLER
int main(void) {
    Callbacks ops = { sum, 0 };
    volatile long local = 555;
    CHECK(touch() == 7 && local == 555);
    CHECK(regs(1, 2, 3, 4, 5, 6) == 21);
    CHECK(ops.handler(1, 2, 3, 4, 5, 6) == 91);
    CHECK(((long (MS *)(long,long,long,long,long,long))ops.handler)(6,5,4,3,2,1) == 56);
    CHECK(invoke(ops.handler, -3) == 87);
    CHECK(factory(77)(6,5,4,3,2,1) == 56);
    CHECK(native_factory(33)(11) == 42);
    CHECK(mixed(7, 1.25f, -2.5, -4, 2.25f, 3.75, 201, -127) == 96);
    Triple t = { 1, 2, 3 };
    Small s = { 7.0f };
    Word w = { .n = 42 };
    Triple r = triple(t, s, w, t, 1);
    CHECK(r.a == 8 && r.b == 44 && r.c == 4 && t.a == 1);
    CHECK(small(s, small(s, s)).f == 21.0f);
    CHECK(word(w, 5).n == 47);
    Large x = { { 1,2,3,4,5,6,7 } };
    Large y = transform(x, 2, 8, -3.0, x, t);
    CHECK(y.a[0] == 3 && y.a[3] == 12 && y.a[4] == 2 && y.a[6] == 10);
    CHECK(x.a[0] == 1 && x.a[3] == 4 && x.a[6] == 7);
    Wide a = (Wide)1 << 92;
    CHECK(wide(a, 99) == a + 99);
    CHECK(ld(3.125L, 7) == 10.125L);
    _Complex float z = __builtin_complex(1.0f, -3.0f);
    _Complex double u = __builtin_complex(-7.0, 11.0);
    CHECK(cf(z) == __builtin_complex(2.0f, -6.0f));
    CHECK(cd(u) == __builtin_complex(-14.0, 22.0));
    CHECK(variable(10L, 2.5, 7L, 4.5, 123) == 149);
#ifdef BYREF_VARARGS
    CHECK(records(9, t, x, a, 123) == 138);
#endif
    CHECK(pick(1, 2, 3.0f, 4, 5.0, 6L, 7.0) == 28);
    CHECK(preserved());
    return 0;
}
#else
MS long sum(long a, long b, long c, long d, long e, long f) {
    return a + b*2 + c*3 + d*4 + e*5 + f*6;
}
long (MS *factory(long n))(long, long, long, long, long, long) {
    return n == 77 ? sum : 0;
}
static long native(long a) { return a + 31; }
long MS (SV *native_factory(long n))(long) {
    return n == 33 ? native : 0;
}
MS long invoke(Handler callback, int a) {
    return callback(a, 2, 3, 4, 5, 6);
}
MS long mixed(long a, float b, double c, short d, float e, double f, unsigned char g, signed char h) {
    return a + (long)(4*b + 4*c + 4*e + 4*f) + d + g + h;
}
MS Triple triple(Triple x, Small s, Word w, Triple y, long n) {
    x.a += (unsigned)s.f;
    x.b += w.n;
    x.c = y.c + n;
    return x;
}
MS Small small(Small x, Small y) { x.f += y.f; return x; }
MS Word word(Word x, long y) { x.n += y; return x; }
MS Large transform(Large x, char n, long a, double b, Large y, Triple t) {
    _Alignas(64) volatile long aligned = n;
    x.a[0] += aligned;
    x.a[3] += a;
    x.a[4] += (long)b;
    x.a[6] = y.a[6] + t.c;
    return x;
}
MS Wide wide(Wide a, Wide b) { return a + b; }
MS long double ld(long double a, long b) { return a + b; }
MS _Complex float cf(_Complex float a) { return a+a; }
MS _Complex double cd(_Complex double a) { return a+a; }
static SV long consume(__builtin_ms_va_list cursor) {
    return (long)__builtin_va_arg(cursor, double);
}
MS long variable(long first, ...) {
    __builtin_ms_va_list ap, aq;
    __builtin_ms_va_start(ap, first);
    __builtin_ms_va_copy(aq, ap);
    long copy = consume(aq);
    __builtin_ms_va_end(aq);
    double f = __builtin_va_arg(ap, double);
    long n = __builtin_va_arg(ap, long);
    double g = __builtin_va_arg(ap, double);
    int last = __builtin_va_arg(ap, int);
    __builtin_ms_va_end(ap);
    return first + copy + (long)(f + g) + n + last;
}
#ifdef BYREF_VARARGS
/* GCC 14 passes these unnamed arguments indirectly but its own va_arg
   reads them inline. Use both callers with Haya as the consumer. */
MS long records(int first, ...) {
    __builtin_ms_va_list ap;
    __builtin_ms_va_start(ap, first);
    Triple t = __builtin_va_arg(ap, Triple);
    Large l = __builtin_va_arg(ap, Large);
    Wide a = __builtin_va_arg(ap, Wide);
    int last = __builtin_va_arg(ap, int);
    __builtin_ms_va_end(ap);
    return first + t.b + l.a[2] + (long)(a >> 92) + last;
}
#endif
MS long pick(int a, int b, float c, int d, double e, ...) {
    _Alignas(64) volatile int tmp = d;
    __builtin_ms_va_list ap;
    __builtin_ms_va_start(ap, e);
    long x = __builtin_va_arg(ap, long);
    double y = __builtin_va_arg(ap, double);
    __builtin_ms_va_end(ap);
    return a+b+(long)c+tmp+(long)e+x+(long)y;
}
MS long reverse(long a) {
    _Alignas(64) volatile long v = 11;
    return clobber(a + v) + 1;
}
#endif
