#include "parallel.h"
#include <stdatomic.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* No object serialization or files between workers. The child and parent
   see the same virtual addresses in a shared mapping inherited at fork.
   Each worker has one private portion with a single writer. The parent
   consumes published objects only after all workers have terminated. */
typedef struct {
    _Atomic int next;
    void *results[];
} Queue;
typedef struct {
    off_t size;
    int index;
} Order;

static int larger_first(const void *a, const void *b) {
    const Order *x = a, *y = b;
    if (x->size != y->size)
        return x->size < y->size ? 1 : -1;
    return x->index - y->index;
}

void **parallel_map(Vec *paths, int jobs, Task run) {
    if (jobs > paths->len) jobs = paths->len;
    if (jobs < 2) return NULL;
    Order *order = ARRAY(Order, paths->len);
    for (int i = 0; i < paths->len; i++) {
        const char *path = paths->data[i];
        struct stat st;
        /* Preserve the consumption order of stdin and named pipes. */
        if (!strcmp(path, "-") || stat(path, &st) || !S_ISREG(st.st_mode))
            return NULL;
        order[i].size = st.st_size;
        order[i].index = i;
    }
    /* Start large inputs early so the last worker is less likely to
       leave all the others idle. Link and output order never change. */
    qsort(order, paths->len, sizeof(Order), larger_first);
    size_t head = align_up(sizeof(Queue) + sizeof(void *) * paths->len, 4096);
    /* Reserve virtual space only. For tight address-space limits retry
       smaller mappings, then fall back to the regular serial path. */
    size_t per = 128u * 1024 * 1024;
    Queue *q;
    for (;;) {
        q = mmap(NULL, head + per * jobs, PROT_READ | PROT_WRITE,
                 MAP_SHARED | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (q != MAP_FAILED) break;
        if (per <= 1024 * 1024) return NULL;
        per /= 4;
    }
    atomic_init(&q->next, 0);
    pid_t children[MAX_JOBS];
    int count = 0;
    for (; count < jobs; count++) {
        pid_t pid = fork();
        if (pid == -1) break; /* remaining workers can drain the queue */
        if (!pid) {
            result_arena((unsigned char *)q + head + per * count, per);
            for (;;) {
                int n = atomic_fetch_add(&q->next, 1);
                if (n >= paths->len) _exit(0);
                int i = order[n].index;
                q->results[i] = run(paths->data[i]);
            }
        }
        children[count] = pid;
    }

    int signal = 0, wait_error = 0;
    bool failed = false;
    for (int i = 0; i < count; i++) {
        int status;
        pid_t pid;
        do {
            pid = waitpid(children[i], &status, 0);
        } while (pid < 0 && errno == EINTR);
        if (pid < 0) {
            wait_error = errno;
        } else if (WIFSIGNALED(status)) {
            signal = WTERMSIG(status);
        } else if (!WIFEXITED(status) ||
                   (WEXITSTATUS(status) && WEXITSTATUS(status) != WORKER_FULL)) {
            failed = true;
        }
    }
    if (wait_error) fatal("cannot wait for compiler worker: %s", strerror(wait_error));
    if (signal) fatal("compiler worker terminated by signal %d", signal);
    if (failed) exit(1); /* A worker already diagnosed its input. */
    if (!count) {
        munmap(q, head + per * jobs);
        return NULL;
    }
    return q->results;
}
