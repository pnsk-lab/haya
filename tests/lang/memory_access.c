#include <stdint.h>
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct Fields {
    unsigned total;
    signed char small;
    unsigned char byte;
    short delta;
    unsigned short code;
    unsigned long wide;
    signed int bits : 6;
    unsigned tag : 9;
};
struct Slot {
    unsigned char pad[129];
    struct Fields f;
    struct Slot *link;
    volatile unsigned status;
    _Atomic unsigned shared;
};

static int calls;

static struct Slot *target(struct Slot *p)
{
    ++calls;
    return p;
}

static struct Fields fresh(unsigned x)
{
    struct Fields f = { .total = x, .bits = -7, .tag = 509 };
    return f;
}

/* The pointers may designate the same record. Keep each operation ordered
   and evaluate nontrivial lvalues only once. */
static unsigned update(struct Slot *a, struct Slot *b, unsigned x)
{
    a->f = fresh(x);
    a->f.total += 129;
    b->f.total ^= x;
    a->f.total -= 7;
    a->f.wide = 0x100000000UL;
    a->f.wide |= 129;
    a->f.wide += 0x80000000UL;
    a->f.wide ^= ~0UL;
    a->f.tag += 5;
    a->f.bits -= 4;
    a->shared = x;
    a->shared += 33;
    a->status = x;
    a->status += 2;
    ++target(a)->f.total;
    return a->f.total++;
}

/* A 64-bit cast may reuse a load, but its extension must follow the source. */
static unsigned long widen(struct Slot *p, unsigned long v)
{
    v = (v << 1) - (unsigned long)p->f.small;
    v = (v << 1) - (unsigned long)p->f.byte;
    v = (v << 1) - (unsigned long)p->f.delta;
    v = (v << 1) - (unsigned long)p->f.code;
    return v - (uintptr_t)p->link;
}

static int truth(unsigned x, struct Slot *p)
{
    if ((_Bool)(p && x) && (unsigned long)(unsigned char)x)
        return 1;
    return 0;
}

int main(void)
{
    struct Slot a = {0}, b = {0};
    CHECK(update(&a, &a, 4) == 123);
    CHECK(a.f.total == 124 && a.f.wide == ~0x180000081UL);
    CHECK(a.f.bits == -11 && a.f.tag == 2);
    CHECK(a.status == 6 && a.shared == 37);
    CHECK(update(&a, &b, 4) == 127);
    CHECK(a.f.total == 128 && b.f.total == 4 && calls == 2);
    a.f.small = -127;
    a.f.byte = 245;
    a.f.delta = -31500;
    a.f.code = 63000;
    a.link = &b;
    CHECK(widen(&a, 1) + (uintptr_t)&b == 52);
    CHECK(!truth(256, &a) && !truth(1, 0) && truth(1, &a));
    return 0;
}
