#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

static volatile sig_atomic_t caught;
static void on_int(int signal) { caught = signal; }

int main(void) {
    char a[L_tmpnam], b[L_tmpnam];
    struct stat st;
    CHECK(tmpnam(a) == a && tmpnam(b) == b && strcmp(a, b));
    CHECK(strlen(a) < L_tmpnam && lstat(a, &st) < 0 && errno == ENOENT);
    char *c = tmpnam(NULL);
    CHECK(c && strcmp(c, a) && strcmp(c, b) && strlen(c) < L_tmpnam);
    CHECK(system(NULL));
    CHECK(setenv("HAYA_COMMAND_RC", "37", 1) == 0);
    int s = system("exit \"$HAYA_COMMAND_RC\"");
    CHECK(WIFEXITED(s) && WEXITSTATUS(s) == 37);

    sigset_t set, original;
    sigemptyset(&set);
    sigaddset(&set, SIGCHLD);
    CHECK(!sigprocmask(SIG_UNBLOCK, &set, &original));
    CHECK(signal(SIGINT, on_int) != SIG_ERR);
    s = system("kill -INT $$");
    CHECK(WIFSIGNALED(s) && WTERMSIG(s) == SIGINT);
    CHECK(!sigprocmask(SIG_SETMASK, &original, &set) && !sigismember(&set, SIGCHLD));
    CHECK(!raise(SIGINT) && caught == SIGINT);
    CHECK(signal(SIGQUIT, SIG_IGN) != SIG_ERR);
    CHECK(!system("kill -QUIT $$"));
    CHECK(waitpid(-1, &s, WNOHANG) == -1 && errno == ECHILD);
    return 0;
}
