/* Lock-free i686 atomics without a C library or thread support. */
#include <stdatomic.h>
#if !defined(__i686__) || !defined(__pentiumpro__) || defined(__STDC_NO_ATOMICS__)
#error inconsistent i686 predefines
#endif
#if ATOMIC_INT_LOCK_FREE != 2 || ATOMIC_LLONG_LOCK_FREE != 2 || ATOMIC_POINTER_LOCK_FREE != 2
#error inconsistent i686 lock-free limits
#endif
#define REQUIRE(e) do { if (!(e)) return __LINE__; } while (0)
_Static_assert(_Alignof(_Atomic long long) == 8, "natural atomic alignment");

static _Atomic int ai;
static _Atomic unsigned char ac;
static _Atomic short as;
static _Atomic long long all;
static _Atomic unsigned long long ull;
static int * _Atomic ap;

static int three(void) { return 3; }
static _Atomic int *address(void) { return &ai; }

int main(void) {
    REQUIRE(address() == &ai);
    REQUIRE(__atomic_is_lock_free(1, &ac) && __atomic_is_lock_free(2, &as) &&
            __atomic_is_lock_free(4, &ai) && __atomic_is_lock_free(8, &all));

    ai = 3;
    REQUIRE(ai == 3);
    REQUIRE((ai += three()) == 6);
    REQUIRE(ai++ == 6 && ai == 7);
    REQUIRE(--ai == 6 && ai == 6);
    REQUIRE((ai *= 7) == 42);
    REQUIRE((ai /= 5) == 8);
    REQUIRE((ai %= 5) == 3);
    REQUIRE((ai <<= 4) == 48);
    REQUIRE((ai >>= 2) == 12);
    REQUIRE((ai &= 10) == 8);
    REQUIRE((ai |= 3) == 11);
    REQUIRE((ai ^= 15) == 4);

    ac = 200;
    REQUIRE((ac += 100) == (unsigned char)44);
    REQUIRE(ac == (unsigned char)44);
    ac = 1;
    REQUIRE((ac -= 2) == (unsigned char)255);
    REQUIRE(ac == (unsigned char)255);
    as = -32000;
    REQUIRE((as += -1000) == (short)32536);

    all = 0x123456789abcdef0ULL;
    REQUIRE(all == 0x123456789abcdef0ULL);
    REQUIRE((all += 0x1111111111111111ULL) == 0x23456789abcdf001ULL);
    REQUIRE((all *= 3) == 0x69d0369d0369d003ULL);
    all = -0x123456789abcdefLL;
    REQUIRE((all /= -0x12345) == 0x100005b0020LL);
    all = -0x123456789abcdefLL;
    REQUIRE((all %= -0x12345) == -0x654f);

    ull = 0xfedcba9876543210ULL;
    REQUIRE((ull >>= 35) == 0x1fdb9753);
    REQUIRE((ull <<= 17) == 0x3fb72ea60000ULL);
    REQUIRE((ull &= 0xffffffff000000ffULL) == 0x3fb700000000ULL);
    REQUIRE((ull |= 0x12345678ULL) == 0x3fb712345678ULL);
    REQUIRE((ull ^= 0xffffffffffffffffULL) == 0xffffc048edcba987ULL);

    int e = 4;
    REQUIRE(__atomic_compare_exchange_n(&ai, &e, 9, 0, 5, 5));
    REQUIRE(ai == 9 && e == 4);
    e = 4;
    REQUIRE(!__atomic_compare_exchange_n(&ai, &e, 8, 0, 5, 5));
    REQUIRE(ai == 9 && e == 9);
    REQUIRE(__atomic_exchange_n(&ai, 2, 5) == 9 && ai == 2);
    REQUIRE(__atomic_fetch_add(&ai, three(), 5) == 2 && ai == 5);
    REQUIRE(__atomic_fetch_sub(&ai, 2, 5) == 5 && ai == 3);
    REQUIRE(__atomic_fetch_or(&ai, 12, 5) == 3 && ai == 15);
    REQUIRE(__atomic_fetch_and(&ai, 9, 5) == 15 && ai == 9);
    REQUIRE(__atomic_fetch_xor(&ai, 15, 5) == 9 && ai == 6);
    REQUIRE(__atomic_load_n(&ai, 5) == 6);
    __atomic_store_n(&ai, 1, 5);
    REQUIRE(ai == 1);
    atomic_store(&ai, 7);
    REQUIRE(atomic_load(&ai) == 7);
    REQUIRE(atomic_fetch_add(&ai, 2) == 7 && atomic_load(&ai) == 9);

    long long le = 1;
    all = 1;
    REQUIRE(__atomic_compare_exchange_n(&all, &le, 0x123456789abcdef0ULL, 0, 5, 5));
    REQUIRE(all == 0x123456789abcdef0ULL && le == 1);
    le = 2;
    REQUIRE(!__atomic_compare_exchange_n(&all, &le, 3, 0, 5, 5));
    REQUIRE(le == (long long)0x123456789abcdef0ULL);
    REQUIRE(__atomic_exchange_n(&all, 5, 5) == (long long)0x123456789abcdef0ULL && all == 5);
    REQUIRE(__atomic_fetch_add(&all, 0x100000001ULL, 5) == 5 && all == 0x100000006ULL);

    ai = 1;
    ai++;
    ai += 2;
    --ai;
    REQUIRE(ai == 3);
    all = 2;
    all++;
    all += 3;
    --all;
    REQUIRE(all == 5);

    int x, *p = &x;
    ap = p;
    REQUIRE(ap == p);
    REQUIRE((ap += 1) == p + 1);
    REQUIRE((ap -= 1) == p);
    REQUIRE(atomic_fetch_add(&ap, 1) == p && ap == p + 1);
    REQUIRE(atomic_fetch_sub(&ap, 1) == p + 1 && ap == p);
    __atomic_thread_fence(5);
    return 0;
}
