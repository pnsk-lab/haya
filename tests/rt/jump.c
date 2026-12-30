#define _GNU_SOURCE
#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

static jmp_buf plain;
static sigjmp_buf with_mask;
static volatile sig_atomic_t delivered;

static void unwind(int n, int value) {
    if (n < 0) return;
    volatile int vla[n + 1];
    vla[n] = value;
    if (n) unwind(n - 1, vla[n]);
    longjmp(plain, vla[n]);
}

static void handler(int sig) { delivered = sig; }

static void escape(int sig, siginfo_t *info, void *ctx) {
    if (info && info->si_signo == sig && ctx)
        siglongjmp(with_mask, sig);
}

int main(void) {
    _Alignas(64) volatile int counter = 0;
    switch (setjmp(plain)) {
    case 0:
        counter++;
        unwind(15, 0);
        return __LINE__;
    case 1:
        counter++;
        _longjmp(plain, -12345);
    case -12345:
        CHECK(counter == 2 && ((uintptr_t)&counter & 63) == 0);
        break;
    default: return __LINE__;
    }

    sigset_t one, old, now;
    CHECK(sigfillset(&one) == 0 && sigismember(&one, SIGRTMAX) == 1);
    CHECK(sigdelset(&one, SIGRTMAX) == 0 && sigismember(&one, SIGRTMAX) == 0);
    CHECK(sigaddset(&one, 0) == -1 && errno == EINVAL);
    CHECK(sigemptyset(&one) == 0 && sigaddset(&one, SIGUSR1) == 0);
    CHECK(sigprocmask(SIG_UNBLOCK, &one, &old) == 0);
    switch (sigsetjmp(with_mask, 0)) {
    case 0:
        CHECK(sigprocmask(SIG_BLOCK, &one, NULL) == 0);
        siglongjmp(with_mask, 0);
    case 1:
        CHECK(sigprocmask(SIG_BLOCK, NULL, &now) == 0 && sigismember(&now, SIGUSR1));
        break;
    default: return __LINE__;
    }

    /* Ordinary return through the kernel signal frame, then a nonlocal
       return which must undo the automatic blocking of the handler's signal. */
    struct sigaction orig, action = { .sa_sigaction = escape, .sa_flags = SA_SIGINFO };
    CHECK(sigaction(SIGUSR1, NULL, &orig) == 0);
    CHECK(signal(SIGUSR1, handler) != SIG_ERR);
    CHECK(raise(SIGUSR1) == 0 && delivered == 0);
    CHECK(sigpending(&now) == 0 && sigismember(&now, SIGUSR1));
    CHECK(sigprocmask(SIG_UNBLOCK, &one, NULL) == 0 && delivered == SIGUSR1);
    CHECK(sigaction(SIGUSR1, &action, NULL) == 0);
    switch (sigsetjmp(with_mask, 1)) {
    case 0:
        raise(SIGUSR1);
        return __LINE__;
    case SIGUSR1:
        CHECK(sigprocmask(SIG_BLOCK, NULL, &now) == 0 && !sigismember(&now, SIGUSR1));
        break;
    default: return __LINE__;
    }
    CHECK(sigaction(SIGUSR1, &orig, NULL) == 0);
    CHECK(sigprocmask(SIG_SETMASK, &old, NULL) == 0);
    return 0;
}
