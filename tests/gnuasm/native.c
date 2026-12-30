/* This subset compiles directly to machine code, without the -S path. */
static int dispatch(unsigned n)
{
    static void *table[] = {&&zero, &&one, &&two};
    goto *table[n % 3];
zero:
    return 5;
one:
    return 8;
two:
    return 13;
}

int main(void)
{
    __asm__("nop");
    __asm__ __volatile__("pause" ::: "memory");
    asm volatile ("lfence" ::: "memory");
    int x = 42, y;
    asm ("" : "+r"(x) :: "memory");
    asm ("" : "=r"(y) : "0"(x));
    if (y != 42) return 1;
    if (dispatch(0) != 5 || dispatch(1) != 8 || dispatch(2) != 13) return 2;
    return 0;
}
