#include <stdarg.h>

long seventh(long, long, long, long, long, long, long);
long __attribute__((ms_abi)) firmware(long, long, long, long, long);

long frame(void) {
    volatile long n = 41;
    return n;
}

long outgoing(void) {
    return seventh(1, 2, 3, 4, 5, 6, 42);
}

__attribute__((noinline))
static int stacked(long a, long b, long c, long d, long e, long f, long g, ...) {
    _Alignas(64) long local = g;
    char array[19];
    if (((unsigned long)&local & 63) || ((unsigned long)array & 15))
        return 0;
    va_list ap;
    va_start(ap, g);
    __int128 h = va_arg(ap, __int128);
    long i = va_arg(ap, long);
#ifdef WITH_FP
    double j = va_arg(ap, double);
    if (j != 2.5)
        return 0;
#endif
    va_end(ap);
    return a+b+c+d+e+f+local+i == 37 && h == ((__int128)8 << 80);
}

__attribute__((noinline))
static long varargs(int n, ...) {
    va_list ap;
    va_start(ap, n);
    long result = 0;
    while (n--)
        result += va_arg(ap, long);
    va_end(ap);
    return result;
}

int exercise(void) {
    if (frame() != 41 || outgoing() != 42)
        return 1;
    if (varargs(7, 1L, 2L, 3L, 4L, 5L, 6L, 7L) != 28)
        return 2;
    if (!stacked(1, 2, 3, 4, 5, 6, 7, (__int128)8 << 80, 9L
#ifdef WITH_FP
                 , 2.5
#endif
                 ))
        return 3;
    if (firmware(1, 2, 3, 4, 5) != 5)
        return 4;
    return 0;
}
