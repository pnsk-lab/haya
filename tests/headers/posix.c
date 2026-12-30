#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stddef.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)
_Static_assert(sizeof(struct stat) == 144, "Linux x86-64 stat");
_Static_assert(offsetof(struct stat, st_size) == 48, "file size field");
_Static_assert(sizeof(struct epoll_event) == 12, "packed Linux event");
_Static_assert(sizeof(pthread_mutex_t) == 40, "glibc mutex");

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static void *worker(void *arg) {
    if (pthread_mutex_lock(&lock)) return NULL;
    *(int *)arg += 2;
    if (pthread_mutex_unlock(&lock)) return NULL;
    return arg;
}

int main(void) {
    int dir = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    struct stat st;
    CHECK(dir >= 0 && fstat(dir, &st) == 0 && S_ISDIR(st.st_mode));
    CHECK(close(dir) == 0);

    pid_t pid = fork();
    if (pid == 0) _exit(23);
    int status;
    CHECK(pid > 0 && waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 23 && !WIFSIGNALED(status));

    int *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(p != MAP_FAILED && *p == 0);
    *p = 40;
    pthread_t t;
    void *result;
    CHECK(pthread_create(&t, NULL, worker, p) == 0);
    CHECK(pthread_join(t, &result) == 0 && result == p && *p == 42);
    CHECK(pthread_mutex_destroy(&lock) == 0);
    CHECK(munmap(p, 4096) == 0);

    fd_set bits;
    FD_ZERO(&bits);
    FD_SET(127, &bits);
    CHECK(FD_ISSET(127, &bits) && !FD_ISSET(63, &bits));
    FD_CLR(127, &bits);
    CHECK(!FD_ISSET(127, &bits));

    int pair[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    struct iovec parts[2] = {{"o", 1}, {"k", 1}};
    CHECK(writev(pair[0], parts, 2) == 2);
    struct pollfd input = {pair[1], POLLIN, 0};
    CHECK(poll(&input, 1, 1000) == 1 && (input.revents & POLLIN));
    char bytes[2];
    CHECK(recv(pair[1], bytes, 2, MSG_WAITALL) == 2);
    CHECK(bytes[0] == 'o' && bytes[1] == 'k');
    CHECK(close(pair[0]) == 0 && close(pair[1]) == 0);
    return 0;
}
