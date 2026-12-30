#include "sieve.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    char *end;
    errno = 0;
    unsigned long n = argc == 2 ? strtoul(argv[1], &end, 10) : 0;
    if (argc != 2 || end == argv[1] || *end || errno || n > 100000000) {
        fputs("usage: primes LIMIT  (0..100000000)\n", stderr);
        return 1;
    }
    size_t count = count_primes((unsigned)n);
    if (count == SIZE_MAX) {
        fputs("out of memory\n", stderr);
        return 1;
    }
    printf("pi(%lu) = %zu\n", n, count);
    return 0;
}
