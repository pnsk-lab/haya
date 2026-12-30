#include <stdatomic.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

static atomic_int counter = 10;
static int calls;

static atomic_int *address(void) {
    ++calls;
    return &counter;
}

static int value(void) {
    return 13;
}

int main(void) {
    CHECK((*address() *= value()) == 130);
    CHECK(calls == 1 && counter == 130);
    CHECK((*address())++ == 130);
    CHECK(++*address() == 132);
    CHECK(calls == 3 && counter == 132);
    CHECK((counter /= 11) == 12);
    CHECK((counter %= 5) == 2);
    CHECK((counter <<= 7) == 256);
    CHECK((counter >>= 6) == 4);
    CHECK((counter |= 65) == 69);
    CHECK((counter &= 63) == 5);
    CHECK((counter ^= 14) == 11);
    CHECK((counter = -21) == -21);
    CHECK((counter /= 4) == -5);
    CHECK((counter %= 3) == -2);
    CHECK((counter *= -2.5) == 5);
    CHECK((counter += 0.75f) == 5);
    CHECK((counter /= 0.25L) == 20);
    CHECK(counter == 20);

    atomic_uchar narrow = 254;
    CHECK((narrow += 4) == 2);
    CHECK((narrow *= 130) == 4);
    CHECK((narrow -= 5) == 255);
    CHECK(narrow++ == 255 && narrow == 0);

    /* Compound operations use the promoted type, then convert the
       result back to the object's type before storing and returning it. */
    atomic_schar signed_byte = -7;
    CHECK((signed_byte /= 0x40000000u) == 3);
    atomic_bool b = 0;
    CHECK((b |= 0x100) == 1);
    CHECK((b &= 0x100) == 0);
    CHECK((b += 0x100000000ULL) == 1);
    CHECK((b += -1) == 0);
    CHECK((b += 0.5) == 1);

    atomic_ullong wide = 0xf000000000000000ULL;
    CHECK((wide >>= 60) == 15);
    CHECK((wide *= 0x1111111111111111ULL) == 0xffffffffffffffffULL);
    CHECK((wide /= 0x100000001ULL) == 0xffffffffULL);

    int data[10];
    _Atomic(int *) p = data;
    CHECK(p++ == data);
    CHECK((p += 6) == data + 7);
    CHECK(--p == data + 6);
    CHECK(atomic_exchange(&p, data + 1) == data + 6);
    int *expected = data + 2;
    CHECK(!atomic_compare_exchange_strong(&p, &expected, data + 8));
    CHECK(expected == data + 1);
    CHECK(atomic_compare_exchange_strong(&p, &expected, data + 8));
    CHECK(atomic_load(&p) == data + 8);

    char bytes[12];
    _Atomic(char *) q = bytes + 2;
    CHECK(atomic_fetch_add(&q, 6) == bytes + 2);
    CHECK(atomic_fetch_sub(&q, 5) == bytes + 8);
    CHECK(atomic_fetch_add(&q, -2) == bytes + 3);
    CHECK(q == bytes + 1);

    int idx = 0;
    int old[2] = { 5, 7 };
    CHECK(!atomic_compare_exchange_strong(address(), old + idx++, value()));
    CHECK(idx == 1 && old[0] == 20 && old[1] == 7);
    CHECK(calls == 4 && counter == 20);

    memory_order orders[] = { memory_order_release, memory_order_acquire };
    idx = 0;
    atomic_store_explicit(&counter, 21, orders[idx++]);
    CHECK(atomic_load_explicit(&counter, orders[idx++]) == 21);
    CHECK(idx == 2);
    return 0;
}
