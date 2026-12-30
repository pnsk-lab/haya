#include <signal.h>
#include <stdlib.h>
#include "process.h"

/* Keep interrupts directed at the command from killing its caller. In
   the child, leave any explicitly ignored signals ignored across exec. */
int system(const char *command) {
    if (!command)
        return system("exit 0") == 0;
    struct sigaction ignore = { .sa_handler = SIG_IGN }, intr, quit;
    struct sigaction reset = { .sa_handler = SIG_DFL };
    sigset_t mask, old;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    if (sigprocmask(SIG_BLOCK, &mask, &old) < 0)
        return -1;
    int result = -1;
    if (sigaction(SIGINT, &ignore, &intr) == 0) {
        if (sigaction(SIGQUIT, &ignore, &quit) == 0) {
            pid_t child = fork();
            if (!child) {
                if ((intr.sa_handler != SIG_IGN && sigaction(SIGINT, &reset, NULL)) ||
                    (quit.sa_handler != SIG_IGN && sigaction(SIGQUIT, &reset, NULL)) ||
                    sigprocmask(SIG_SETMASK, &old, NULL))
                    _exit(127);
                exec_shell(command);
            }
            if (child > 0)
                result = wait_command(child);
            sigaction(SIGQUIT, &quit, NULL);
        }
        sigaction(SIGINT, &intr, NULL);
    }
    sigprocmask(SIG_SETMASK, &old, NULL);
    return result;
}
