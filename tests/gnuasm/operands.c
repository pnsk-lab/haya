#include <stdio.h>
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

/* Basic assembly uses literal '%' characters. Extended assembly uses
   doubled '%' and may concatenate the template and constraint strings. */
__asm__(".text\n.globl add_extra\n.type add_extra,@function\n"
        "add_extra:\n\tleal 31(%rdi), %eax\n\tret\n"
        ".size add_extra, .-add_extra\n");
extern int add_extra(int);

static int fixed_arg(int value)
{
    register int x asm("r12") = value;
    asm volatile ("addl $2, %%r12d" : "+r"(x) :: "cc");
    return x;
}

static unsigned rotate(unsigned value, int bits)
{
    asm ("roll %%cl, %0" : "+r"(value) : "c"(bits) : "cc");
    return value;
}

static unsigned combine(unsigned left, unsigned right)
{
    unsigned result;
    __asm__ __inline__ __volatile__(
        "add%z[dst] %[arg], %[dst]"
        : [dst] "=&" "r"(result)
        : [arg] "r"(left), "[dst]"(right)
        : "cc");
    return result;
}

static int select_reg(int value)
{
    int out;
    asm ("movl %1, %0" : "=a,r"(out) : "I,r"(value));
    return out;
}

int main(void)
{
    CHECK(add_extra(11) == 42);
    CHECK(fixed_arg(40) == 42);
    CHECK(select_reg(12) == 12 && select_reg(-1) == -1);

    int data[] = {3, 5, 7};
    int *at = data;
    asm volatile ("addl %1, %0" : "+m"(*at++) : "i"(8) : "cc");
    asm volatile ("addl $4, %0" : "+r"(*at++) :: "cc");
    asm volatile ("movl %1, %0" : "=m"(*at++) : "r"(21));
    CHECK(at == data + 3 && data[0] == 11 && data[1] == 9 && data[2] == 21);

    int less, equal;
    asm ("cmpl %3, %2" : "=@ccl"(less), "=@cce"(equal)
         : "r"(data[1]), "r"(data[0]));
    CHECK(less == 1 && equal == 0);

    long pair[] = {13, 19};
    long high;
    asm ("movq %H1, %0" : "=r"(high) : "m"(pair));
    CHECK(high == 19);
    double f = 4.25;
    asm ("addsd %1, %0" : "+x"(f) : "x"(2.5));
    CHECK(f == 6.75);

    unsigned total = 12345;
    for (unsigned i = 0; i < 129; ++i)
        total = combine(rotate(total, (int)(i & 31)), i * 73u + 1);
    printf("%u\n", total);
    return 0;
}
