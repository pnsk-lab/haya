/* Linux x86-64 signal masks contain 64 bits. The public sigset_t has
   extra space for ABI compatibility. Leave signals 32 and 33 reserved,
   matching the numbering in hosted programs. */
#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#define WEAK __attribute__((weak))
#define RESERVED (3UL << 31)
#define BIT(sig) (1UL << ((sig) - 1))

static int invalid(void) { errno = EINVAL; return -1; }
static int valid(int sig) { return (unsigned)sig - 1 < 64 && sig != 32 && sig != 33; }

static int status(long result) {
    if (result >= 0)
        return 0;
    errno = (int)-result;
    return -1;
}

WEAK int __libc_current_sigrtmin(void) { return 34; }
WEAK int __libc_current_sigrtmax(void) { return 64; }

WEAK int sigemptyset(sigset_t *set) {
    memset(set, 0, sizeof(*set));
    return 0;
}

WEAK int sigfillset(sigset_t *set) {
    sigemptyset(set);
    set->__words[0] = ~RESERVED;
    return 0;
}

WEAK int sigaddset(sigset_t *set, int sig) {
    if (!valid(sig)) return invalid();
    set->__words[0] |= BIT(sig);
    return 0;
}

WEAK int sigdelset(sigset_t *set, int sig) {
    if (!valid(sig)) return invalid();
    set->__words[0] &= ~BIT(sig);
    return 0;
}

WEAK int sigismember(const sigset_t *set, int sig) {
    if ((unsigned)sig - 1 >= 64) return invalid();
    return !!(set->__words[0] & BIT(sig));
}

WEAK int sigprocmask(int how, const sigset_t *set, sigset_t *old) {
    unsigned long mask = set ? set->__words[0] & ~RESERVED : 0;
    return status(syscall(SYS_rt_sigprocmask, how, set ? &mask : NULL, old, 8));
}

WEAK int sigpending(sigset_t *set) {
    enum { RT_SIGPENDING = 127 };
    return status(syscall(RT_SIGPENDING, set, 8));
}

/* A handler using SA_SIGINFO has the same address representation.
   The kernel's field order differs from struct sigaction in signal.h. */
typedef struct {
    sighandler_t handler;
    unsigned long flags;
    void (*restorer)(void);
    unsigned long mask;
} KernelAction;
extern void __haya_restore_rt(void) WEAK;

WEAK int sigaction(int sig, const struct sigaction *act, struct sigaction *old) {
    enum { RESTORER = 0x04000000 };
    if (!valid(sig)) return invalid();
    KernelAction a, prev;
    if (act) {
        if (!__haya_restore_rt) { errno = ENOSYS; return -1; }
        a.handler = act->sa_handler;
        a.flags = (unsigned)act->sa_flags | RESTORER;
        a.restorer = __haya_restore_rt;
        a.mask = act->sa_mask.__words[0] & ~RESERVED;
    }
    if (status(syscall(SYS_rt_sigaction, sig, act ? &a : NULL, old ? &prev : NULL, 8)))
        return -1;
    if (old) {
        old->sa_handler = prev.handler;
        old->sa_flags = (int)prev.flags;
        old->sa_restorer = prev.restorer;
        sigemptyset(&old->sa_mask);
        old->sa_mask.__words[0] = prev.mask;
    }
    return 0;
}

WEAK sighandler_t signal(int sig, sighandler_t handler) {
    struct sigaction act = { .sa_handler = handler, .sa_flags = SA_RESTART }, old;
    if (sigaddset(&act.sa_mask, sig) || sigaction(sig, &act, &old))
        return SIG_ERR;
    return old.sa_handler;
}
