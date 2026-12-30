#ifndef SIEVE_H
#define SIEVE_H
#include <stddef.h>

/* Return the number of primes <= limit, or SIZE_MAX on allocation failure. */
size_t count_primes(unsigned limit);
#endif
