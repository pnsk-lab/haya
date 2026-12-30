#include <stdio.h>
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

/* Repeated expansion must create independent, block-local labels. */
#define POSITIVE(value) ({                                              \
    __label__ positive, done;                                           \
    int out = 0;                                                        \
    asm goto ("testl %0,%0; jg %l[positive]" :: "r"(value) : "cc"      \
              : positive);                                              \
    goto done;                                                          \
positive:                                                               \
    out = 1;                                                            \
done:                                                                   \
    out;                                                                \
})

static int local_labels(int a, int b)
{
    return 2 * POSITIVE(a) + POSITIVE(b);
}

/* Read-write outputs count twice in the numeric asm-goto label index.
   Both the fallthrough and taken edges must write the result back. */
static unsigned increment(unsigned x)
{
    asm goto ("addl $1,%0; jc %l2" : "+r"(x) :: "cc" : carry);
    return x + 100;
carry:
    return x + 200;
}

/* Three targets leave zero, one and two VLA lifetimes respectively.
   Returning to 'again' must reclaim space before the next allocation. */
static int stack_test(int n, int count)
{
    int rounds = 0, fallen = 0, escaped = 0, checked = 0;
again:
    if (++rounds > count) {
        CHECK(fallen == count / 4 && escaped == count / 4);
        CHECK(checked == count / 4 * 3);
        return 0;
    }
    volatile int a[n];
    a[n - 1] = 71;
    int mode = rounds & 3;
    {
        volatile int b[n + 1];
        b[n] = 29;
        asm volatile goto inline (
            "cmpl $1, %[mode]; je %l[inner]\n\t"
            "cmpl $2, %[mode]; je %l[outer]\n\t"
            "cmpl $3, %[mode]; je %l[again]"
            :: [mode] "r"(mode) : "memory", "cc" : inner, outer, again);
        ++fallen;
    inner:
        CHECK(b[n] == 29);
        if (mode == 1) ++escaped;
    }
outer:
    CHECK(a[n - 1] == 71);
    ++checked;
    goto again;
}

int main(int argc, char **argv)
{
    (void)argv;
    CHECK(local_labels(10, -5) == 2 && local_labels(-5, 10) == 1);
    CHECK(local_labels(0, -7) == 0 && local_labels(9, 1) == 3);
    CHECK(increment(41) == 142 && increment(~0u) == 200);
    unsigned sum = 0;
    for (int i = -128; i < 128; ++i)
        sum = sum * 13 + increment((unsigned)i) + (unsigned)local_labels(i, -i);
    printf("%u\n", sum);
    return stack_test(1024, argc > 1 ? 8192 : 16);
}
