#include "sieve.h"
#include <stdint.h>
#include <stdlib.h>

size_t count_primes(unsigned limit) {
    if (limit < 2)
        return 0;
    /* Slot k represents 2*k+1. Strike out only odd multiples from p*p. */
    size_t end = ((size_t)limit + 1) / 2;
    unsigned char *marked = calloc(end, 1);
    if (!marked)
        return SIZE_MAX;
    size_t total = 1;  /* 2 */
    for (size_t k = 1; k < end; k++) {
        if (marked[k])
            continue;
        total++;
        size_t p = 2 * k + 1;
        if (p * p <= limit)
            for (size_t j = (p * p) / 2; j < end; j += p)
                marked[j] = 1;
    }
    free(marked);
    return total;
}
