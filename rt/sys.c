/* Linux x86-64 system interfaces for the single-threaded static runtime.
   The startup object provides syscall(), which returns the raw kernel value. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/sendfile.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

static int last_error;

int *__errno_location(void) {
    return &last_error;
}

/* Only the top 4095 machine-word values encode errors. */
static long checked(long r) {
    if ((unsigned long)r >= (unsigned long)-4095) {
        last_error = (int)-r;
        return -1;
    }
    return r;
}

#define CALL(...) checked(syscall(__VA_ARGS__))
#define STATUS(...) ((int)CALL(__VA_ARGS__))

/* Files and descriptors */
static int need_mode(int flags) {
    return (flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE;
}

int openat(int dir, const char *path, int flags, ...) {
    mode_t mode = 0;
    if (need_mode(flags)) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    return STATUS(SYS_openat, dir, path, flags, mode);
}

int open(const char *path, int flags, ...) {
    mode_t mode = 0;
    if (need_mode(flags)) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    return STATUS(SYS_openat, AT_FDCWD, path, flags, mode);
}

int creat(const char *path, mode_t mode) {
    return open(path, O_CREAT | O_TRUNC | O_WRONLY, mode);
}

int fcntl(int fd, int cmd, ...) {
    va_list ap;
    long arg;
    switch (cmd) {
    case F_GETFD: case F_GETFL: case F_GETSIG:
    case F_GETPIPE_SZ: case F_GET_SEALS:
        arg = 0;
        break;
    case F_GETOWN: {
        /* F_GETOWN_EX keeps negative process-group IDs distinct from errors. */
        enum { get_owner_ex = 16, owner_pgrp = 2 };
        struct { int type; pid_t pid; } owner;
        if (STATUS(SYS_fcntl, fd, get_owner_ex, &owner) < 0)
            return -1;
        return owner.type == owner_pgrp ? -owner.pid : owner.pid;
    }
    case F_GETLK: case F_SETLK: case F_SETLKW:
    case F_OFD_GETLK: case F_OFD_SETLK: case F_OFD_SETLKW:
        va_start(ap, cmd);
        arg = (long)va_arg(ap, struct flock *);
        va_end(ap);
        break;
    case F_DUPFD: case F_DUPFD_CLOEXEC: case F_SETFD: case F_SETFL:
    case F_SETOWN: case F_SETSIG: case F_SETPIPE_SZ: case F_ADD_SEALS:
        va_start(ap, cmd);
        arg = va_arg(ap, int);
        va_end(ap);
        break;
    default:
        errno = EINVAL;
        return -1;
    }
    return STATUS(SYS_fcntl, fd, cmd, arg);
}

int close(int fd) { return STATUS(SYS_close, fd); }
int dup(int fd) { return STATUS(SYS_dup, fd); }
int dup2(int fd, int to) { return STATUS(SYS_dup2, fd, to); }
int dup3(int fd, int to, int flags) { return STATUS(SYS_dup3, fd, to, flags); }
int pipe(int fds[2]) { return STATUS(SYS_pipe, fds); }
int pipe2(int fds[2], int flags) { return STATUS(SYS_pipe2, fds, flags); }
int flock(int fd, int op) { return STATUS(SYS_flock, fd, op); }
int fsync(int fd) { return STATUS(SYS_fsync, fd); }
int fdatasync(int fd) { return STATUS(SYS_fdatasync, fd); }
int truncate(const char *path, off_t n) { return STATUS(SYS_truncate, path, n); }
int ftruncate(int fd, off_t n) { return STATUS(SYS_ftruncate, fd, n); }
int fallocate(int fd, int mode, off_t off, off_t n) {
    return STATUS(SYS_fallocate, fd, mode, off, n);
}
ssize_t read(int fd, void *p, size_t n) { return CALL(SYS_read, fd, p, n); }
ssize_t write(int fd, const void *p, size_t n) { return CALL(SYS_write, fd, p, n); }
off_t lseek(int fd, off_t off, int whence) { return CALL(SYS_lseek, fd, off, whence); }
ssize_t pread(int fd, void *p, size_t n, off_t off) { return CALL(SYS_pread64, fd, p, n, off); }
ssize_t pwrite(int fd, const void *p, size_t n, off_t off) {
    return CALL(SYS_pwrite64, fd, p, n, off);
}
ssize_t readv(int fd, const struct iovec *iov, int n) { return CALL(SYS_readv, fd, iov, n); }
ssize_t writev(int fd, const struct iovec *iov, int n) { return CALL(SYS_writev, fd, iov, n); }
ssize_t sendfile(int to, int from, off_t *off, size_t n) {
    return CALL(SYS_sendfile, to, from, off, n);
}
int poll(struct pollfd *p, nfds_t n, int timeout) { return STATUS(SYS_poll, p, n, timeout); }
int select(int n, fd_set *r, fd_set *w, fd_set *x, struct timeval *timeout) {
    return STATUS(SYS_select, n, r, w, x, timeout);
}

int isatty(int fd) {
    unsigned int attrs[16];
    return STATUS(SYS_ioctl, fd, TCGETS, attrs) == 0;
}

/* Paths and file metadata */
_Static_assert(sizeof(struct stat) == 144, "Linux x86-64 stat layout");
int stat(const char *path, struct stat *s) { return STATUS(SYS_stat, path, s); }
int fstat(int fd, struct stat *s) { return STATUS(SYS_fstat, fd, s); }
int lstat(const char *path, struct stat *s) { return STATUS(SYS_lstat, path, s); }
int fstatat(int dir, const char *path, struct stat *s, int flags) {
    return STATUS(SYS_newfstatat, dir, path, s, flags);
}
int access(const char *path, int mode) { return STATUS(SYS_access, path, mode); }
int faccessat(int dir, const char *path, int mode, int flags) {
    if (flags)
        return STATUS(SYS_faccessat2, dir, path, mode, flags);
    return STATUS(SYS_faccessat, dir, path, mode);
}
int chmod(const char *path, mode_t mode) { return STATUS(SYS_chmod, path, mode); }
int fchmod(int fd, mode_t mode) { return STATUS(SYS_fchmod, fd, mode); }
int fchmodat(int dir, const char *path, mode_t mode, int flags) {
    if (flags)
        return STATUS(SYS_fchmodat2, dir, path, mode, flags);
    return STATUS(SYS_fchmodat, dir, path, mode);
}
int chown(const char *path, uid_t uid, gid_t gid) {
    return STATUS(SYS_chown, path, uid, gid);
}
int fchown(int fd, uid_t uid, gid_t gid) { return STATUS(SYS_fchown, fd, uid, gid); }
int lchown(const char *path, uid_t uid, gid_t gid) {
    return STATUS(SYS_lchown, path, uid, gid);
}
int fchownat(int dir, const char *path, uid_t uid, gid_t gid, int flags) {
    return STATUS(SYS_fchownat, dir, path, uid, gid, flags);
}
mode_t umask(mode_t mask) { return (mode_t)CALL(SYS_umask, mask); }
int mkdir(const char *path, mode_t mode) { return STATUS(SYS_mkdir, path, mode); }
int mkdirat(int dir, const char *path, mode_t mode) {
    return STATUS(SYS_mkdirat, dir, path, mode);
}
int rmdir(const char *path) { return STATUS(SYS_rmdir, path); }
int chdir(const char *path) { return STATUS(SYS_chdir, path); }
int fchdir(int fd) { return STATUS(SYS_fchdir, fd); }
int link(const char *from, const char *to) { return STATUS(SYS_link, from, to); }
int linkat(int a, const char *from, int b, const char *to, int flags) {
    return STATUS(SYS_linkat, a, from, b, to, flags);
}
int unlink(const char *path) { return STATUS(SYS_unlink, path); }
int unlinkat(int dir, const char *path, int flags) {
    return STATUS(SYS_unlinkat, dir, path, flags);
}
int rename(const char *from, const char *to) { return STATUS(SYS_rename, from, to); }
int renameat(int a, const char *from, int b, const char *to) {
    return STATUS(SYS_renameat, a, from, b, to);
}
int renameat2(int a, const char *from, int b, const char *to, unsigned flags) {
    return STATUS(SYS_renameat2, a, from, b, to, flags);
}
int symlink(const char *target, const char *path) { return STATUS(SYS_symlink, target, path); }
int symlinkat(const char *target, int dir, const char *path) {
    return STATUS(SYS_symlinkat, target, dir, path);
}
ssize_t readlink(const char *path, char *buf, size_t n) {
    return CALL(SYS_readlink, path, buf, n);
}
ssize_t readlinkat(int dir, const char *path, char *buf, size_t n) {
    return CALL(SYS_readlinkat, dir, path, buf, n);
}
int utime(const char *path, const struct utimbuf *times) {
    return STATUS(SYS_utime, path, times);
}
int utimes(const char *path, const struct timeval times[2]) {
    return STATUS(SYS_utimes, path, times);
}
int futimens(int fd, const struct timespec times[2]) {
    return STATUS(SYS_utimensat, fd, NULL, times, 0);
}
int utimensat(int dir, const char *path, const struct timespec times[2], int flags) {
    return STATUS(SYS_utimensat, dir, path, times, flags);
}

char *getcwd(char *buf, size_t n) {
    int own = !buf;
    if (own) {
        if (!n)
            n = PATH_MAX;
        buf = malloc(n);
        if (!buf)
            return NULL;
    } else if (!n) {
        errno = EINVAL;
        return NULL;
    }
    if (CALL(SYS_getcwd, buf, n) >= 0) {
        if (buf[0] == '/')
            return buf;
        errno = ENOENT;
    }
    if (own) {
        int saved = errno;
        free(buf);
        errno = saved;
    }
    return NULL;
}

/* Mappings */
void *mmap(void *addr, size_t n, int prot, int flags, int fd, off_t off) {
    return (void *)CALL(SYS_mmap, addr, n, prot, flags, fd, off);
}
int munmap(void *addr, size_t n) { return STATUS(SYS_munmap, addr, n); }
int mprotect(void *addr, size_t n, int prot) { return STATUS(SYS_mprotect, addr, n, prot); }
int madvise(void *addr, size_t n, int advice) { return STATUS(SYS_madvise, addr, n, advice); }
int msync(void *addr, size_t n, int flags) { return STATUS(SYS_msync, addr, n, flags); }
int memfd_create(const char *name, unsigned flags) {
    return STATUS(SYS_memfd_create, name, flags);
}
void *mremap(void *addr, size_t oldsz, size_t newsz, int flags, ...) {
    void *to = NULL;
    if (flags & MREMAP_FIXED) {
        va_list ap;
        va_start(ap, flags);
        to = va_arg(ap, void *);
        va_end(ap);
    }
    return (void *)CALL(SYS_mremap, addr, oldsz, newsz, flags, to);
}

/* Processes and resource limits */
pid_t getpid(void) { return STATUS(SYS_getpid); }
pid_t getppid(void) { return STATUS(SYS_getppid); }
pid_t gettid(void) { return STATUS(SYS_gettid); }
uid_t getuid(void) { return (uid_t)CALL(SYS_getuid); }
uid_t geteuid(void) { return (uid_t)CALL(SYS_geteuid); }
gid_t getgid(void) { return (gid_t)CALL(SYS_getgid); }
gid_t getegid(void) { return (gid_t)CALL(SYS_getegid); }
int uname(struct utsname *u) { return STATUS(SYS_uname, u); }
int getrusage(int who, struct rusage *r) { return STATUS(SYS_getrusage, who, r); }
int getrlimit(int res, struct rlimit *r) { return STATUS(SYS_getrlimit, res, r); }
int setrlimit(int res, const struct rlimit *r) { return STATUS(SYS_setrlimit, res, r); }
int getpagesize(void) { return 4096; }

long sysconf(int name) {
    struct rlimit r;
    switch (name) {
    case _SC_PAGESIZE: return getpagesize();
    case _SC_CLK_TCK: return 100;
    case _SC_VERSION: return _POSIX_VERSION;
    case _SC_IOV_MAX: return IOV_MAX;
    case _SC_OPEN_MAX:
        if (getrlimit(RLIMIT_NOFILE, &r) < 0)
            return -1;
        return r.rlim_cur > LONG_MAX ? LONG_MAX : (long)r.rlim_cur;
    default:
        errno = EINVAL;
        return -1;
    }
}

pid_t fork(void) { return STATUS(SYS_fork); }
int execve(const char *path, char *const argv[], char *const envp[]) {
    return STATUS(SYS_execve, path, argv, envp);
}
int execv(const char *path, char *const argv[]) { return execve(path, argv, environ); }
pid_t wait4(pid_t pid, int *status, int flags, struct rusage *r) {
    return STATUS(SYS_wait4, pid, status, flags, r);
}
pid_t wait3(int *status, int flags, struct rusage *r) { return wait4(-1, status, flags, r); }
pid_t waitpid(pid_t pid, int *status, int flags) { return wait4(pid, status, flags, NULL); }
pid_t wait(int *status) { return waitpid(-1, status, 0); }
int kill(pid_t pid, int sig) { return STATUS(SYS_kill, pid, sig); }
int raise(int sig) { return STATUS(SYS_tgkill, getpid(), gettid(), sig); }

_Noreturn void _exit(int status) {
    syscall(SYS_exit_group, status);
    for (;;)
        syscall(SYS_exit, status);
}
_Noreturn void _Exit(int status) { _exit(status); }

/* Clocks and sleep */
int gettimeofday(struct timeval *tv, void *tz) { return STATUS(SYS_gettimeofday, tv, tz); }
int clock_gettime(clockid_t id, struct timespec *t) { return STATUS(SYS_clock_gettime, id, t); }
int clock_getres(clockid_t id, struct timespec *t) { return STATUS(SYS_clock_getres, id, t); }
int clock_settime(clockid_t id, const struct timespec *t) {
    return STATUS(SYS_clock_settime, id, t);
}
int clock_nanosleep(clockid_t id, int flags, const struct timespec *t, struct timespec *rem) {
    /* The POSIX interface returns the error number directly. */
    return (int)-syscall(SYS_clock_nanosleep, id, flags, t, rem);
}
int nanosleep(const struct timespec *t, struct timespec *rem) {
    return STATUS(SYS_nanosleep, t, rem);
}
int usleep(useconds_t us) {
    struct timespec t = {us / 1000000, (us % 1000000) * 1000};
    return nanosleep(&t, NULL);
}
unsigned sleep(unsigned seconds) {
    struct timespec t = {seconds, 0}, rem = {0};
    if (!nanosleep(&t, &rem))
        return 0;
    if (errno != EINTR)
        return seconds;
    return (unsigned)rem.tv_sec + (rem.tv_nsec != 0);
}

ssize_t getrandom(void *p, size_t n, unsigned flags) {
    return CALL(SYS_getrandom, p, n, flags);
}
int getentropy(void *p, size_t n) {
    if (n > 256) {
        errno = EIO;
        return -1;
    }
    unsigned char *dst = p;
    while (n) {
        ssize_t r = getrandom(dst, n, 0);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0) {
            if (!r)
                errno = EIO;
            return -1;
        }
        dst += r;
        n -= (size_t)r;
    }
    return 0;
}
