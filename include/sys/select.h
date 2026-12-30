#ifndef HAYA_SYS_SELECT_H
#define HAYA_SYS_SELECT_H

#include <__haya_types.h>

#define FD_SETSIZE 1024
typedef long fd_mask;
typedef struct { unsigned long __bits[FD_SETSIZE / 64]; } fd_set;

#define FD_SET(n, s) ((void)((s)->__bits[(n) / 64] |= 1UL << ((n) % 64)))
#define FD_CLR(n, s) ((void)((s)->__bits[(n) / 64] &= ~(1UL << ((n) % 64))))
#define FD_ISSET(n, s) (((s)->__bits[(n) / 64] & (1UL << ((n) % 64))) != 0)
#define FD_ZERO(s) do { \
    fd_set *__haya_set = (s); \
    for (int __haya_i = 0; __haya_i < FD_SETSIZE / 64; ++__haya_i) \
        __haya_set->__bits[__haya_i] = 0; \
} while (0)

int select(int, fd_set *, fd_set *, fd_set *, struct timeval *);
int pselect(int, fd_set *, fd_set *, fd_set *, const struct timespec *, const sigset_t *);

#endif
