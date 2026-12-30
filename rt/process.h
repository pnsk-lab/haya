/* Shared by the single-threaded command and pipe helpers. */
#ifndef HAYA_PROCESS_H
#define HAYA_PROCESS_H
#include <errno.h>
#include <sys/wait.h>
#include <unistd.h>

static _Noreturn void exec_shell(const char *command) {
    char *args[] = {"sh", "-c", "--", (char *)command, NULL};
    execv("/bin/sh", args);
    _exit(127);
}

static int wait_command(pid_t pid) {
    int status;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR)
            return -1;
    return status;
}
#endif
