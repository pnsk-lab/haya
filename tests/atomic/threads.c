#include <pthread.h>
#include <stdatomic.h>

enum { THREADS = 4, STEPS = 10001 };
struct Job { unsigned index, calls; };
static atomic_int start, ready, increments;
static atomic_uint fetched, cas_count;
static atomic_ulong toggles;

static void *worker(void *arg) {
    struct Job *job = arg;
    unsigned long bit = 1UL << job->index;
    ++ready;
    while (!atomic_load_explicit(&start, memory_order_acquire)) {}
    for (int i = 0; i < STEPS; ++i) {
        ++increments;
        atomic_fetch_add_explicit(&fetched, 1, memory_order_relaxed);
        unsigned n = atomic_load(&cas_count);
        while (!atomic_compare_exchange_weak(&cas_count, &n, n + 1)) {}
        /* A failed hardware CAS may retry the update, but must not
           evaluate the source operand a second time. */
        toggles ^= (++job->calls, bit);
    }
    atomic_fetch_xor(&toggles, bit << THREADS);
    return 0;
}

int main(void) {
    pthread_t threads[THREADS];
    struct Job jobs[THREADS] = {0};
    for (unsigned i = 0; i < THREADS; ++i) {
        jobs[i].index = i;
        if (pthread_create(&threads[i], 0, worker, &jobs[i])) return __LINE__;
    }
    while (ready < THREADS) {}
    atomic_store_explicit(&start, 1, memory_order_release);
    for (unsigned i = 0; i < THREADS; ++i) {
        if (pthread_join(threads[i], 0)) return __LINE__;
        if (jobs[i].calls != STEPS) return __LINE__;
    }
    if (increments != THREADS * STEPS) return __LINE__;
    if (fetched != THREADS * STEPS) return __LINE__;
    if (cas_count != THREADS * STEPS) return __LINE__;
    if (toggles != (1UL << (2 * THREADS)) - 1) return __LINE__;
    return 0;
}
