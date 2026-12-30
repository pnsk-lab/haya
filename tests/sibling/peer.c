#include <stdarg.h>

extern long forward(int, int, int, int, int, int, int);
extern int shuffle(int, int);
extern double offset(double, long, double);
extern int read_marker(void);
extern void record(int);
extern unsigned iterate(unsigned);
extern long stack_arg(int);
extern int escape(int);
extern int truncate_result(int);
extern int var_target(int);
extern int var_source(int, ...);
extern int ms_target(int);
extern int __attribute__((ms_abi)) ms_source(int);

int marker;
long seven(int a, int b, int c, int d, int e, int f, int g) {
    return a + 2*b + 3*c + 4*d + 5*e + 6*f + 7*g;
}
int compare(int a, int b) { return a - b; }
double mix(double a, long b, double c) { return 2*a - b + 3*c; }
int read_ptr(const int *n) { return *n; }
void save(int x) { marker = x; }
long long wide(int n) { return 0xa00000000LL + n; }
int var(int n, ...) {
    va_list ap;
    va_start(ap, n);
    n += va_arg(ap, int);
    va_end(ap);
    return n;
}
int __attribute__((ms_abi)) ms(int n) { return n + 5; }

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
int main(void) {
    CHECK(forward(7, 6, 5, 4, 3, 2, 1) == 84);
    CHECK(shuffle(7, 3) == -3);
    CHECK(offset(5, 1, 3) == 19);
    record(31);
    CHECK(read_marker() == 31);
    CHECK(stack_arg(1) == 140);
    CHECK(escape(34) == 34);
    CHECK(truncate_result(0x2ff) == -1);
    CHECK(var_target(6) == 18 && var_source(9, 3.0) == -9);
    CHECK(ms_target(3) == 8 && ms_source(5) == 3);
    unsigned a = 0, b = 1;
    for (unsigned i = 0; i < 500000; ++i) {
        unsigned sum = a + b;
        a = b;
        b = sum;
    }
    CHECK(iterate(500000) == a);
    return 0;
}
