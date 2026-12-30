#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

int main(void) {
    CHECK(!popen(":", "") && errno == EINVAL);
    CHECK(!popen(":", "rw") && errno == EINVAL);
    CHECK(!popen(":", "r+") && errno == EINVAL);
    CHECK(!popen(":", "ree") && errno == EINVAL);
    FILE *out = popen("read -r line && test \"$line\" = hello && ! read -r extra", "w");
    CHECK(out && fcntl(fileno(out), F_GETFD) == 0);
    CHECK(fputs("hello\n", out) >= 0);
    FILE *in = popen("printf 'abc\\n'; exit 42", "re");
    CHECK(in && (fcntl(fileno(in), F_GETFD) & FD_CLOEXEC));
    CHECK(pclose(out) == 0);
    char buf[20];
    CHECK(fgets(buf, sizeof buf, in) && !strcmp(buf, "abc\n"));
    CHECK(fgetc(in) == EOF && feof(in));
    int s = pclose(in);
    CHECK(WIFEXITED(s) && WEXITSTATUS(s) == 42);

    /* The read endpoint may already be the child's standard input. */
    CHECK(close(STDIN_FILENO) == 0);
    out = popen("read -r x && test \"$x\" = foo", "we");
    CHECK(out && fputs("foo\n", out) >= 0 && !pclose(out));
    CHECK(waitpid(-1, &s, WNOHANG) == -1 && errno == ECHILD);
    return 0;
}
