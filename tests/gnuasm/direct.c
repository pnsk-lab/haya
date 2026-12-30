/* Memory displacements, immediate tails and flags in the native path. */
#include <stdio.h>

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
static unsigned cells[] = {5, 9, 29};

static unsigned add_once(unsigned x) {
    static unsigned calls;
    asm volatile ("addl $1, %0" : "+m"(calls) :: "cc");
    asm volatile ("addl %1, %0" : "+r"(x) : "m"(calls) : "cc");
    return x;
}

int main(void) {
    asm volatile ("lock; addl $7, %0; xorl $0x12345678, %1"
                  : "+m"(cells[0]), "+m"(cells[1]) :: "cc");
    CHECK(cells[0] == 12 && cells[1] == (9u ^ 0x12345678u));
    unsigned old = 23, carry = 0;
    asm volatile ("lock xaddl %0, %1" : "+r"(old), "+m"(cells[0]) :: "cc");
    CHECK(old == 12 && cells[0] == 35);
    asm volatile ("btrl $0, %1" : "=@ccc"(carry), "+m"(cells[0]) :: "cc");
    CHECK(carry == 1 && cells[0] == 34);
    CHECK(add_once(4) == 5 && add_once(8) == 10);

    unsigned n = 0, picked;
    register unsigned *base asm("r13") = cells;
    register unsigned long i asm("r12") = 1;
    asm volatile ("movl 4(%1,%2,4), %0" : "=r"(picked) : "r"(base), "r"(i) : "memory");
    CHECK(picked == 29);
    asm ("testl %1,%1; cmovnel %1,%0; roll $3,%0; notl %0"
         : "+r"(n) : "r"(picked) : "cc");
    CHECK(n == ~(29u << 3));
    unsigned long long wide;
    asm ("movabsq $0xabcdef1278563412, %0; bswapq %0" : "=r"(wide));
    CHECK(wide == 0x1234567812efcdabULL);

    double x = 8.0;
    asm ("divsd %1, %0; addsd %2, %0; sqrtsd %0, %0"
         : "+&x"(x) : "x"(4.0), "x"(7.0));
    CHECK(x == 3.0);
    printf("%u %u\n", n, picked);
    return 0;
}
