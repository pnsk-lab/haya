/* Register values distinguish the three live frames under probe(). */
#define MARK(k) __asm__ volatile (                            \
    "mov $" #k "3, %%ebx\n\t"                                 \
    "mov $" #k "12, %%r12d\n\tmov $" #k "13, %%r13d\n\t"       \
    "mov $" #k "14, %%r14d\n\tmov $" #k "15, %%r15d"           \
    ::: "rbx", "r12", "r13", "r14", "r15")
#define NOINLINE __attribute__((noinline))

extern int probe(void);
extern void *expect[6];

int leaf(int n) { return n + 1; }

int red(int n) {
    volatile unsigned char small[32];
    small[7] = n;
    return small[7];
}

NOINLINE int dynamic(int n) {
    volatile unsigned char vla[n];
    vla[n-1] = 4;
    expect[1] = __builtin_return_address(0);
    MARK(1);
    return probe() + vla[n-1];
}

NOINLINE __attribute__((section(".text.padded"))) int padded(int n) {
    _Alignas(4096) volatile unsigned char page[2048];
    page[100] = 3;
    expect[2] = __builtin_return_address(0);
    MARK(2);
    if (n > 50)
        __asm__ volatile (".rept 271\n\tnop\n\t.endr");
    return dynamic(n) + page[100];
}

NOINLINE int normal(int n) {
    expect[3] = __builtin_return_address(0);
    MARK(3);
    return padded(n) + 2;
}

NOINLINE int large(int n) {
    volatile unsigned char big[2048];
    big[0] = 1;
    expect[4] = __builtin_return_address(0);
    return normal(n) + big[0] + 2*n + n*n;
}

/* Promoting the incoming parameter puts its save area after 'big'.
   The displacement then needs several bytes in a DWARF expression. */
NOINLINE int deep(int n) {
    _Alignas(128) volatile unsigned char big[2048];
    big[20] = 5;
    expect[5] = __builtin_return_address(0);
    return large(n) + big[20] + 2*n + n*n;
}
