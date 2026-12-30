/* Exercise the static startup's raw syscall bridge, including argument six. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

int main(void) {
    char name[] = ".haya-test-XXXXXX";
    int fd = mkstemp(name);
    CHECK(fd >= 0);
    struct utimbuf when = {1700000001, 1700000002};
    struct stat before;
    CHECK(utime(name, &when) == 0 && fstat(fd, &before) == 0);
    CHECK(before.st_atime == when.actime && before.st_mtime == when.modtime);
    struct timeval precise[2] = {{1700000003, 456000}, {1700000004, 789000}};
    CHECK(utimes(name, precise) == 0 && fstat(fd, &before) == 0);
    CHECK(before.st_atime == precise[0].tv_sec && before.st_mtime == precise[1].tv_sec);
    CHECK(before.st_mtim.tv_nsec == precise[1].tv_usec * 1000);
    precise[1].tv_usec = 1000000;
    CHECK(utimes(name, precise) == -1 && errno == EINVAL);
    /* Leave both IDs unchanged. Only exercise the freshly created file. */
    CHECK(chown(name, (uid_t)-1, (gid_t)-1) == 0);
    CHECK(fchown(fd, (uid_t)-1, (gid_t)-1) == 0);
    CHECK(lchown(name, (uid_t)-1, (gid_t)-1) == 0);
    CHECK(fchownat(AT_FDCWD, name, (uid_t)-1, (gid_t)-1, AT_SYMLINK_NOFOLLOW) == 0);
    CHECK(unlink(name) == 0);
    CHECK(utime(name, NULL) == -1 && errno == ENOENT);
    CHECK(utimes(name, NULL) == -1 && errno == ENOENT);
    CHECK(open(name, O_RDONLY) == -1 && errno == ENOENT);
    CHECK(fcntl(fd, F_SETFD, FD_CLOEXEC) == 0);
    CHECK(fcntl(fd, F_GETFD) == FD_CLOEXEC);
    CHECK(fchmod(fd, 0600) == 0);

    off_t page = sysconf(_SC_PAGESIZE);
    CHECK(page == 4096);
    CHECK(lseek(fd, 0x100000000L + page, SEEK_SET) == 0x100000000L + page);
    CHECK(pwrite(fd, "haya", 4, page) == 4);
    struct stat s;
    CHECK(fstat(fd, &s) == 0 && S_ISREG(s.st_mode));
    CHECK(s.st_size == page + 4 && (s.st_mode & 0777) == 0600);

    char *p = mmap(NULL, page, PROT_READ, MAP_PRIVATE, fd, page);
    CHECK(p != MAP_FAILED && memcmp(p, "haya", 4) == 0);
    CHECK(mprotect(p, page, PROT_READ | PROT_WRITE) == 0);
    p[0] = 'H';
    char buf[4];
    CHECK(pread(fd, buf, 4, page) == 4 && buf[0] == 'h');
    CHECK(munmap(p, page) == 0);
    CHECK(mmap(NULL, page, PROT_READ, MAP_PRIVATE, fd, 1) == MAP_FAILED);
    CHECK(errno == EINVAL);
    CHECK(close(fd) == 0);
    CHECK(close(fd) == -1 && errno == EBADF);

    struct timespec t;
    struct timeval tv;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &t) == 0);
    CHECK(t.tv_nsec >= 0 && t.tv_nsec < 1000000000L);
    CHECK(gettimeofday(&tv, NULL) == 0 && tv.tv_usec >= 0 && tv.tv_usec < 1000000);

    int fds[2], status;
    CHECK(pipe(fds) == 0);
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        close(fds[0]);
        _Exit(write(fds[1], "ok", 2) == 2 ? 37 : 38);
    }
    CHECK(close(fds[1]) == 0);
    CHECK(read(fds[0], buf, sizeof(buf)) == 2 && memcmp(buf, "ok", 2) == 0);
    CHECK(close(fds[0]) == 0);
    CHECK(waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 37);
    return 0;
}
