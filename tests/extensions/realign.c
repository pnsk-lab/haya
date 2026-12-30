#include <stdint.h>
#include <stdarg.h>

/* Both frames realign their locals. Their RBP chain and return addresses
   must agree with the compiler builtins even after a dynamic allocation. */
typedef struct { _Alignas(64) long x; } Block;

__attribute__((noinline)) static long use(Block b, volatile char *v) {
    return b.x + *v;
}

__attribute__((noinline)) static long probe(void *parent, void *pc, long a, long b,
                                           long c, long d, long e, ...) {
    Block block = {a + b + c + d + e};
    _Alignas(128) volatile char vla[e];
    vla[0] = 7;
    if ((uintptr_t)vla % 128 || (uintptr_t)&block % 64)
        return -1;
    long n = use(block, vla);
    if (__builtin_frame_address(1) != parent || __builtin_return_address(1) != pc)
        return -2;
    va_list ap;
    va_start(ap, e);
    n += va_arg(ap, long);
    n += va_arg(ap, long);
    va_end(ap);
    return n;
}

__attribute__((noinline)) static long outer(long n) {
    _Alignas(4096) volatile long local = n;
    long r = probe(__builtin_frame_address(0), __builtin_return_address(0),
                   1, 2, 3, 4, local, 11L, 17L);
    return r + local;
}

int main(void) {
    for (int n = 1; n < 500; n += 17)
        if (outer(n) != 45 + 2 * n)
            return 1;
    return 0;
}
