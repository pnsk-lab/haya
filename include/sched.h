#ifndef HAYA_SCHED_H
#define HAYA_SCHED_H

#include <__haya_types.h>

#define SCHED_OTHER 0
#define SCHED_FIFO 1
#define SCHED_RR 2
#define SCHED_BATCH 3
#define SCHED_IDLE 5
#define SCHED_DEADLINE 6
#define SCHED_RESET_ON_FORK 0x40000000
struct sched_param { int sched_priority; };

int sched_getparam(pid_t, struct sched_param *);
int sched_setparam(pid_t, const struct sched_param *);
int sched_getscheduler(pid_t);
int sched_setscheduler(pid_t, int, const struct sched_param *);
int sched_get_priority_max(int);
int sched_get_priority_min(int);
int sched_rr_get_interval(pid_t, struct timespec *);
int sched_yield(void);
int sched_getcpu(void);

#define CPU_SETSIZE 1024
typedef struct { unsigned long __bits[CPU_SETSIZE / 64]; } cpu_set_t;
#define CPU_ZERO(s) do { \
    cpu_set_t *__haya_set = (s); \
    for (int __haya_i = 0; __haya_i < CPU_SETSIZE / 64; ++__haya_i) \
        __haya_set->__bits[__haya_i] = 0; \
} while (0)
#define CPU_SET(n,s) do { \
    size_t __haya_n = (n); \
    if (__haya_n < CPU_SETSIZE) (s)->__bits[__haya_n / 64] |= 1UL << (__haya_n % 64); \
} while (0)
#define CPU_CLR(n,s) do { \
    size_t __haya_n = (n); \
    if (__haya_n < CPU_SETSIZE) (s)->__bits[__haya_n / 64] &= ~(1UL << (__haya_n % 64)); \
} while (0)
#define CPU_ISSET(n,s) ((size_t)(n) < CPU_SETSIZE && \
                        (((s)->__bits[(size_t)(n) / 64] >> ((size_t)(n) % 64)) & 1UL))
#define CPU_COUNT(s) __sched_cpucount(sizeof(cpu_set_t), (s))
int __sched_cpucount(size_t, const cpu_set_t *);
int sched_getaffinity(pid_t, size_t, cpu_set_t *);
int sched_setaffinity(pid_t, size_t, const cpu_set_t *);

#endif
