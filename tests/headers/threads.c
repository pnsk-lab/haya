#include <threads.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)
static once_flag once = ONCE_FLAG_INIT;
static int count;
static tss_t key;

static void init(void) { ++count; }

static int worker(void *arg) {
    call_once(&once, init);
    CHECK(tss_get(key) == NULL);
    CHECK(tss_set(key, arg) == thrd_success && tss_get(key) == arg);
    return 0;
}

int main(void) {
    mtx_t lock;
    cnd_t cond;
    CHECK(mtx_init(&lock, mtx_plain) == thrd_success);
    CHECK(cnd_init(&cond) == thrd_success);
    CHECK(mtx_lock(&lock) == thrd_success);
    CHECK(cnd_signal(&cond) == thrd_success);
    CHECK(mtx_unlock(&lock) == thrd_success);
    cnd_destroy(&cond);
    mtx_destroy(&lock);

    thrd_t t;
    int result;
    call_once(&once, init);
    CHECK(tss_create(&key, NULL) == thrd_success);
    CHECK(tss_set(key, &count) == thrd_success);
    CHECK(thrd_create(&t, worker, &result) == thrd_success);
    CHECK(thrd_join(t, &result) == thrd_success);
    CHECK(tss_get(key) == &count && count == 1);
    tss_delete(key);
    return result;
}
