#include <limits.h>
#include <stdatomic.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

/* Exercise each register width, both sign and zero extension, and ensure
   that no operation touches the neighbouring elements. */
#define CHECK_TYPE(T, start, next) do {                                      \
    _Atomic(T) a[3] = { 17, (start), 29 };                                   \
    CHECK(atomic_is_lock_free(&a[1]));                                      \
    CHECK(atomic_load(&a[1]) == (start));                                   \
    CHECK(atomic_exchange(&a[1], (next)) == (start));                       \
    T expected[3] = { 31, (start), 43 };                                    \
    CHECK(!atomic_compare_exchange_strong(&a[1], expected + 1, 73));        \
    CHECK(expected[0] == 31 && expected[1] == (next) && expected[2] == 43); \
    CHECK(atomic_compare_exchange_strong(&a[1], expected + 1, (start)));    \
    CHECK(expected[1] == (next));                                           \
    CHECK(atomic_fetch_add(&a[1], 2) == (start));                            \
    CHECK(atomic_fetch_sub(&a[1], 2) == (T)((start) + 2));                   \
    CHECK(atomic_fetch_and(&a[1], 127) == (start));                         \
    CHECK(atomic_fetch_or(&a[1], 32) == ((start) & 127));                   \
    CHECK(atomic_fetch_xor(&a[1], 97) == (((start) & 127) | 32));           \
    CHECK(a[1] == ((((start) & 127) | 32) ^ 97));                           \
    atomic_store(&a[1], (next));                                            \
    CHECK(a[0] == 17 && a[1] == (next) && a[2] == 29);                      \
} while (0)

int main(void) {
    CHECK_TYPE(signed char, -119, -78);
    CHECK_TYPE(unsigned char, 220u, 199u);
    CHECK_TYPE(short, -29999, -2176);
    CHECK_TYPE(unsigned short, 65431u, 33899u);
    CHECK_TYPE(int, -123456789, -2134567890);
    CHECK_TYPE(unsigned, 3444555666u, 4000123456u);
    CHECK_TYPE(long, -40000000007L, -30000000011L);
    CHECK_TYPE(unsigned long long, 0xfedcba9876543210ULL, 0xbadc0ffee1234567ULL);

    atomic_int i = ATOMIC_VAR_INIT(INT_MAX);
    CHECK(atomic_fetch_add(&i, 1) == INT_MAX);
    CHECK(atomic_fetch_sub(&i, 1) == INT_MIN);
    CHECK(i == INT_MAX);
    atomic_ulong u = 0;
    CHECK(atomic_fetch_sub_explicit(&u, 1, memory_order_relaxed) == 0);
    CHECK(atomic_fetch_add_explicit(&u, 3, memory_order_acq_rel) == ULONG_MAX);
    CHECK(atomic_load_explicit(&u, memory_order_acquire) == 2);

    atomic_bool b;
    atomic_init(&b, 0);
    CHECK(atomic_exchange(&b, 1) == 0);
    _Bool expected = 0;
    CHECK(!atomic_compare_exchange_strong(&b, &expected, 0));
    CHECK(expected && atomic_exchange(&b, 0));

    atomic_flag flag = ATOMIC_FLAG_INIT;
    CHECK(!atomic_flag_test_and_set(&flag));
    CHECK(atomic_flag_test_and_set(&flag));
    atomic_flag_clear_explicit(&flag, memory_order_release);
    CHECK(!atomic_flag_test_and_set_explicit(&flag, memory_order_acquire));
    atomic_flag_clear(&flag);
    atomic_thread_fence(memory_order_seq_cst);
    atomic_signal_fence(memory_order_seq_cst);
    return 0;
}
