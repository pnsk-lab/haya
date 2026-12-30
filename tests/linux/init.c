/* A self-contained PID 1 for a disposable VM, built with Haya -static.
   Do not print the success marker until the child and pipe checks pass. */
#include <fcntl.h>
#include <string.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

static void say(const char *s) {
    write(1, s, strlen(s));
}

#if defined(TEST_COMPILER) || defined(TEST_IA32)
/* All executables live in the guest's RAM filesystem. */
static int run(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0)
        return 0;
    if (!pid) {
#ifdef TEST_SELF
        if (!strcmp(argv[0], "/haya")) {
            char *env[] = {"HAYA_HOME=.", NULL};
            execve(argv[0], argv, env);
            _exit(127);
        }
#endif
        execv(argv[0], argv);
        _exit(127);
    }
    int status;
    return waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status);
}
#endif

#ifdef TEST_SELF
#include "bootstrap.h"

static int same_image(void) {
    int a = open("/haya", O_RDONLY);
    int b = open("/rebuilt", O_RDONLY);
    if (a < 0 || b < 0)
        return 0;
    char left[8192], right[8192];
    for (;;) {
        ssize_t n = read(a, left, sizeof left);
        if (n < 0 || read(b, right, sizeof right) != n || memcmp(left, right, n))
            return 0;
        if (!n)
            break;
    }
    close(a);
    close(b);
    return 1;
}
#endif

#ifdef TEST_MODULE
static int check_module(void) {
    /* In the isolated guest the module just registers a filesystem.
       No mount or firmware operation is needed to check its lifecycle. */
    enum { NR_finit_module = 313, NR_delete_module = 176 }; /* Linux x86-64 */
    int fd = open("/efivarfs.ko", O_RDONLY);
    if (fd < 0 || syscall(NR_finit_module, fd, "", 0)) {
        say("HAYA-MODULE-FAIL load efivarfs\n");
        return 14;
    }
    close(fd);
    if (syscall(NR_delete_module, "efivarfs", 0)) {
        say("HAYA-MODULE-FAIL unload efivarfs\n");
        return 15;
    }
    say("HAYA-MODULE-OK load unload efivarfs\n");
    return 0;
}
#endif

int main(int argc, char **argv) {
    struct utsname u;
    int fds[2], status;
    unsigned witness = 0;
    const unsigned token = 0x27182818u;
    if (getpid() != 1 || uname(&u) < 0 || strcmp(u.sysname, "Linux") ||
        strcmp(u.machine, "x86_64"))
        return 1;
    say("HAYA-INIT Linux ");
    say(u.release);
    say(" ");
    say(u.machine);
    say(" pid=1\n");
#ifdef TEST_MODULE
    if (argc > 1) {
        if (argc != 2 || strcmp(argv[1], "haya-module-check"))
            return 13;
        int rc = check_module();
        if (rc)
            return rc;
    }
#else
    (void)argc;
    (void)argv;
#endif
    if (pipe(fds))
        return 2;
    pid_t child = fork();
    if (child < 0)
        return 3;
    if (!child) {
        close(fds[0]);
        if (getppid() != 1 || write(fds[1], &token, sizeof token) != sizeof token)
            _exit(4);
        _exit(42);
    }
    close(fds[1]);
    if (read(fds[0], &witness, sizeof witness) != sizeof witness || witness != token)
        return 5;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) ||
        WEXITSTATUS(status) != 42)
        return 6;
#ifdef TEST_IA32
    char *compat[] = {"/compat32", NULL};
    if (!run(compat)) {
        say("HAYA-IA32-FAIL /compat32\n");
        return 12;
    }
    say("HAYA-IA32-OK ELF32 vDSO getpid clock_gettime64\n");
#endif
#ifdef TEST_COMPILER
    char *cc[] = {"/haya", "-static", "-O2", "-j2", "/main.c", "/sieve.c", "-o", "/primes", NULL};
    char *primes[] = {"/primes", "100000", NULL};
#ifdef TEST_SELF
    say("HAYA-INIT building runtime and embedded resources\n");
    if (!run(build_runtime) || !run(build_math) || !run(build_packer) || !run(build_resources))
        return 9;
    say("HAYA-INIT rebuilding Haya in guest\n");
    if (!run(build_compiler))
        return 10;
    if (!same_image()) {
        say("HAYA-SELF-FAIL rebuilt compiler differs\n");
        return 11;
    }
    say("HAYA-SELF-OK identical compiler image\n");
    cc[0] = "/rebuilt";
#endif
    say("HAYA-INIT compiling /primes\n");
    if (!run(cc))
        return 7;
    if (!run(primes))
        return 8;
#ifdef TEST_SQLITE
    char *build_sqlite[] = {cc[0], "-static", "-DSQLITE_THREADSAFE=0",
                            "-DSQLITE_OMIT_LOAD_EXTENSION", "/check-sqlite.c", "/sqlite3.c",
                            "-lm", "-o", "/check-sqlite", NULL};
    char *sqlite[] = {"/check-sqlite", NULL};
    say("HAYA-INIT compiling SQLite in guest\n");
    if (!run(build_sqlite) || !run(sqlite)) {
        say("HAYA-SQLITE-FAIL guest compile or SQL checks\n");
        return 16;
    }
#endif
#endif
    say("HAYA-BOOT-OK uname fork pipe waitpid\n");
    for (;;)
        sleep(60);
}
