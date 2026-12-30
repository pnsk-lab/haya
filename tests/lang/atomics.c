#include <stdatomic.h>
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static atomic_int count = ATOMIC_VAR_INIT(7);
static atomic_flag gate = ATOMIC_FLAG_INIT;

int main(void)
{
    CHECK(atomic_load(&count) == 7);
    CHECK(atomic_fetch_add(&count, 5) == 7);
    CHECK(atomic_fetch_sub_explicit(&count, 3, memory_order_relaxed) == 12);
    CHECK(atomic_exchange(&count, 10) == 9);
    int expected = 9;
    CHECK(!atomic_compare_exchange_strong(&count, &expected, 18));
    CHECK(expected == 10 && atomic_load(&count) == 10);
    CHECK(atomic_compare_exchange_strong(&count, &expected, 18));
    CHECK(expected == 10 && atomic_load(&count) == 18);
    atomic_store_explicit(&count, -3, memory_order_release);
    CHECK(atomic_load_explicit(&count, memory_order_acquire) == -3);

    atomic_ulong bits;
    atomic_init(&bits, 0x100000000UL);
    CHECK(atomic_fetch_or(&bits, 0x33UL) == 0x100000000UL);
    CHECK(atomic_fetch_xor(&bits, 0x11UL) == 0x100000033UL);
    CHECK(atomic_fetch_and(&bits, 0xffUL) == 0x100000022UL);
    CHECK(atomic_load(&bits) == 0x22UL);
    CHECK(!atomic_flag_test_and_set(&gate));
    CHECK(atomic_flag_test_and_set(&gate));
    atomic_flag_clear(&gate);
    CHECK(!atomic_flag_test_and_set(&gate));

    int a = 2, b = 5;
    _Atomic(int *) ptr;
    atomic_init(&ptr, &a);
    CHECK(atomic_exchange(&ptr, &b) == &a);
    CHECK(*atomic_load(&ptr) == 5);
    atomic_thread_fence(memory_order_seq_cst);
    return 0;
}
