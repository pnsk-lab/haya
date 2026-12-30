#define _POSIX_C_SOURCE 200809L
#include "state.h"
#include <stdint.h>
#ifndef SINGLE_THREAD
#include <pthread.h>
#endif

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

_Thread_local int ticket;
static _Thread_local int cookie = 13;  /* distinct from state.c's cookie */

static int start(int n) {
    CHECK((uintptr_t)&record % 64 == 0 && (uintptr_t)scratch % 128 == 0);
    CHECK(record.anchor == &anchor && *record.anchor == 9);
    CHECK(value_address() == &record.value && record.value == 17);
    CHECK(ticket == 0 && cookie == 13);
    for (unsigned i = 0; i < sizeof scratch; ++i) CHECK(!scratch[i]);
    ticket = n;
    cookie = 2 * n;
    scratch[0] = n;
    CHECK(advance() == 107 && record.value == 17 + n);
    return 0;
}

static int finish(int n) {
    CHECK(ticket == n && cookie == 2 * n);
    CHECK(scratch[0] == n && scratch[258] == n + 1);
    CHECK(advance() == 209 && *value_address() == 17 + 2 * n);
    return 0;
}

#ifndef SINGLE_THREAD
typedef struct { int n, status; uintptr_t addr; } Task;
static pthread_barrier_t ready;

static void *worker(void *arg) {
    Task *t = arg;
    t->status = start(t->n);
    t->addr = (uintptr_t)value_address();
    /* Keep both threads alive while comparing their TLS storage. */
    pthread_barrier_wait(&ready);
    if (!t->status) t->status = finish(t->n);
    return 0;
}
#endif

int main(void) {
    int rc = start(3);
    if (rc) return rc;
#ifndef SINGLE_THREAD
    pthread_t a, b;
    Task x = { .n = 7 }, y = { .n = 11 };
    CHECK(!pthread_barrier_init(&ready, 0, 2));
    CHECK(!pthread_create(&a, 0, worker, &x));
    CHECK(!pthread_create(&b, 0, worker, &y));
    CHECK(!pthread_join(a, 0) && !pthread_join(b, 0));
    CHECK(!pthread_barrier_destroy(&ready));
    if (x.status || y.status) return x.status ? x.status : y.status;
    CHECK(x.addr != y.addr && x.addr != (uintptr_t)value_address());
    CHECK(y.addr != (uintptr_t)value_address());
#endif
    return finish(3);
}
