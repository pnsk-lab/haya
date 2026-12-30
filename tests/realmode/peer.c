#include "abi.h"

Word __attribute__((regparm(3))) transform(unsigned n, Word value) {
    return value ^ ((Word)n << 32);
}

/* Key uses two argument words. A following register pair cannot be split. */
Word combine(Key key, Word value, signed char delta, unsigned short count) {
    return value + (key.bytes[0] + key.bytes[4] + delta + count);
}

Reply collect(int seed, ...) {
    __builtin_va_list ap, copy;
    __builtin_va_start(ap, seed);
    Reply r = __builtin_va_arg(ap, Reply);
    __builtin_va_copy(copy, ap);
    r.value += __builtin_va_arg(copy, Word);
    r.key.bytes[4] += seed;
    r.sum += (int)__builtin_va_arg(ap, Word);
    r.sum += __builtin_va_arg(ap, int);
    __builtin_va_end(copy);
    __builtin_va_end(ap);
    return r;
}

signed char narrow(Reply reply) {
    return reply.sum - 100;
}
