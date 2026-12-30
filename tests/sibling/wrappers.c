/* Exercise both the straight-through ABI path and argument reordering. */
extern long seven(int, int, int, int, int, int, int);
extern int compare(int, int);
extern double mix(double, long, double);
extern int read_ptr(const int *);
extern void save(int);
extern long long wide(int);
extern int var(int, ...);
extern int __attribute__((ms_abi)) ms(int);
extern int marker;

long forward(int a, int b, int c, int d, int e, int f, int g) {
    return seven(a, b, c, d, e, f, g);
}
int shuffle(int a, int b) { return compare(b + 1, a); }
double offset(double a, long b, double c) { return mix(c, b + 1, a); }
int read_marker(void) { return read_ptr(&marker); }
void record(int n) { save(n); }

static unsigned __attribute__((noinline)) fib(unsigned n, unsigned prev, unsigned next) {
    if (!n) return prev;
    return fib(n - 1, next, prev + next);
}

unsigned iterate(unsigned n) { return fib(n, 0, 1); }

/* These functions need normal calls. */
long stack_arg(int n) { return seven(n, 2, 3, 4, 5, 6, 7); }
int escape(int n) { return read_ptr(&n); }
int truncate_result(int n) { return (signed char)wide(n); }
int var_target(int n) { return var(n, 12); }
int var_source(int n, ...) { return compare(0, n); }
int ms_target(int n) { return ms(n); }
int __attribute__((ms_abi)) ms_source(int n) { return compare(n, 2); }
