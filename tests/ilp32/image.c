/* Link at fixed external symbol addresses to compare the complete initialized
   value (including relocation addends, x87 padding and record alignment). */
extern unsigned long cells[5];
extern int callback(int);
struct payload {
    unsigned char lead;
    unsigned long *element;
    unsigned long numeric;
    int (*function)(int);
    long long large;
    long double real;
    struct { int *p; int n; } nested;
};
struct payload image __attribute__((section(".image"))) = {
    0x81, &cells[4], (unsigned long)&cells[2], callback,
    -0x100000003LL, 1.125L, { (int *)cells, 17 }
};

static int seen;
__attribute__((constructor)) static void setup(void) { ++seen; }
__attribute__((destructor)) static void reset(void) { seen = 0; }
static int first(int x) { return x + seen; }
static int second(int x) { return first(x); }
int entry(int x) { return second(x); }
extern int entry_alias(int) __attribute__((alias("entry")));
