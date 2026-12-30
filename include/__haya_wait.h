#ifndef HAYA_WAIT_STATUS_H
#define HAYA_WAIT_STATUS_H

#define WEXITSTATUS(s) (((s) >> 8) & 255)
#define WTERMSIG(s) ((s) & 127)
#define WSTOPSIG(s) WEXITSTATUS(s)
#define WIFEXITED(s) (WTERMSIG(s) == 0)
#define WIFSIGNALED(s) ((unsigned)(WTERMSIG(s) - 1) < 126U)
#define WIFSTOPPED(s) (((s) & 255) == 127)
#define WIFCONTINUED(s) ((s) == 0xffff)
#define WCOREDUMP(s) ((s) & 128)
#define W_STOPCODE(sig) (((sig) << 8) | 127)
#define W_EXITCODE(code, sig) (((code) << 8) | (sig))

#endif
