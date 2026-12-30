/* Single-threaded byte and UTF-8 streams for the standalone Linux runtime. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wchar.h>
#include "process.h"

struct _IO_FILE {
    FILE *next;
    int fd, flags, mode;
    pid_t child;      /* popen only */
    bool eof, error, writing, own_buf;
    signed char orientation; /* zero until the first byte (-1) or wide (+1) I/O */
    unsigned char *buf;
    size_t cap, pos, end; /* input [pos, end), output [0, end) */
    unsigned char push[8];
    unsigned pushed;
};

static unsigned char in_buf[BUFSIZ], out_buf[BUFSIZ];
static FILE err = { .fd = 2, .flags = O_WRONLY, .mode = _IONBF };
static FILE out = {
    .next = &err, .fd = 1, .flags = O_WRONLY, .mode = -1,
    .buf = out_buf, .cap = BUFSIZ
};
static FILE in = {
    .next = &out, .fd = 0, .flags = O_RDONLY, .mode = _IOFBF,
    .buf = in_buf, .cap = BUFSIZ
};
FILE *stdin = &in, *stdout = &out, *stderr = &err;
static FILE *streams = &in;

int fwide(FILE *f, int mode) {
    if (!f->orientation && mode)
        f->orientation = mode > 0 ? 1 : -1;
    return f->orientation;
}

static int fail(FILE *f, int code) {
    f->error = true;
    errno = code;
    return EOF;
}

static size_t send_bytes(FILE *f, const unsigned char *p, size_t n) {
    size_t sent = 0;
    while (sent < n) {
        ssize_t r = write(f->fd, p + sent, n - sent);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0) {
            fail(f, r ? errno : EIO);
            break;
        }
        sent += (size_t)r;
    }
    return sent;
}

static int drain(FILE *f) {
    size_t sent = send_bytes(f, f->buf, f->end);
    f->end -= sent;
    if (!f->end)
        return 0;
    /* Preserve the pending suffix for retry after a partial write. */
    if (sent)
        memmove(f->buf, f->buf + sent, f->end);
    return EOF;
}

static off_t unread(FILE *f) {
    return (off_t)(f->end - f->pos) + f->pushed;
}

static int sync_input(FILE *f) {
    off_t n = unread(f);
    if (n && lseek(f->fd, -n, SEEK_CUR) < 0)
        return EOF;
    f->pos = f->end = f->pushed = 0;
    return 0;
}

int fflush(FILE *f) {
    if (!f) {
        int result = 0;
        for (FILE *s = streams; s; s = s->next)
            if (s->writing && drain(s) == EOF)
                result = EOF;
        return result;
    }
    if (f->fd < 0)
        return fail(f, EBADF);
    if (f->writing)
        return drain(f);
    if (sync_input(f) == EOF && errno != ESPIPE)
        return fail(f, errno);
    return 0;
}

static int start_write(FILE *f) {
    if (f->fd < 0 || (f->flags & O_ACCMODE) == O_RDONLY)
        return fail(f, EBADF);
    if (!f->writing) {
        if (sync_input(f) == EOF)
            return fail(f, errno);
        f->writing = true;
        if (f->mode < 0) {
            int saved = errno;
            f->mode = isatty(f->fd) ? _IOLBF : _IOFBF;
            errno = saved;
        }
    }
    return 0;
}

/* Both orientations share the byte buffer. Only the public entry points
   establish orientation, so wide calls can use the same short-I/O logic. */
static size_t write_bytes(const void *data, size_t len, FILE *f) {
    if (start_write(f) == EOF)
        return 0;
    const unsigned char *p = data;
    size_t done = 0;
    while (done < len) {
        size_t n = len - done;
        if (!f->end && n >= f->cap) {
            done += send_bytes(f, p + done, n);
            break;
        }
        if (n > f->cap - f->end)
            n = f->cap - f->end;
        memcpy(f->buf + f->end, p + done, n);
        f->end += n;
        if (f->end == f->cap ||
            (f->mode == _IOLBF && memchr(p + done, '\n', n))) {
            if (drain(f) == EOF)
                break;
        }
        done += n;
    }
    return done;
}

size_t fwrite(const void *data, size_t size, size_t count, FILE *f) {
    if (!size || !count || (f->orientation >= 0 && fwide(f, -1) > 0))
        return 0;
    if (count > SIZE_MAX / size) {
        fail(f, EOVERFLOW);
        return 0;
    }
    return write_bytes(data, size * count, f) / size;
}

int fputc(int c, FILE *f) {
    size_t end = f->end;
    if (f->orientation < 0 && f->writing && end + 1 < f->cap &&
        ((unsigned char)c != '\n' || f->mode != _IOLBF)) {
        f->buf[end] = (unsigned char)c;
        f->end = end + 1;
        return (unsigned char)c;
    }
    unsigned char ch = (unsigned char)c;
    return fwrite(&ch, 1, 1, f) ? ch : EOF;
}

int putc(int c, FILE *f) { return fputc(c, f); }
int putchar(int c) { return fputc(c, stdout); }

int fputs(const char *s, FILE *f) {
    if (fwide(f, -1) > 0)
        return EOF;
    size_t n = strlen(s);
    return !n || write_bytes(s, n, f) == n ? 0 : EOF;
}

int puts(const char *s) {
    return fputs(s, stdout) < 0 ? EOF : putchar('\n');
}

static int start_read(FILE *f) {
    if (f->fd < 0 || (f->flags & O_ACCMODE) == O_WRONLY)
        return fail(f, EBADF);
    if (f->writing) {
        if (drain(f) == EOF)
            return EOF;
        f->writing = false;
    }
    return 0;
}

static size_t receive(FILE *f, unsigned char *buf, size_t len) {
    if (f == stdin && stdout->writing && stdout->mode == _IOLBF)
        fflush(stdout);
    ssize_t n;
    do {
        n = read(f->fd, buf, len);
    } while (n < 0 && errno == EINTR);
    if (n < 0)
        f->error = true;
    else if (!n)
        f->eof = true;
    return n > 0 ? (size_t)n : 0;
}

static size_t read_bytes(void *data, size_t len, FILE *f) {
    if (start_read(f) == EOF || f->eof)
        return 0;
    unsigned char *p = data;
    size_t done = 0;
    while (f->pushed && done < len)
        p[done++] = f->push[--f->pushed];
    while (done < len) {
        size_t n = len - done;
        if (f->pos == f->end) {
            if (n >= f->cap) {
                size_t got = receive(f, p + done, n);
                if (!got)
                    break;
                done += got;
                continue;
            }
            f->pos = 0;
            f->end = receive(f, f->buf, f->cap);
            if (!f->end)
                break;
        }
        if (n > f->end - f->pos)
            n = f->end - f->pos;
        memcpy(p + done, f->buf + f->pos, n);
        done += n;
        f->pos += n;
    }
    return done;
}

size_t fread(void *data, size_t size, size_t count, FILE *f) {
    if (!size || !count || (f->orientation >= 0 && fwide(f, -1) > 0))
        return 0;
    if (count > SIZE_MAX / size) {
        fail(f, EOVERFLOW);
        return 0;
    }
    return read_bytes(data, size * count, f) / size;
}

static int next_byte(FILE *f) {
    if (f->pushed)
        return f->push[--f->pushed];
    if (!f->writing && f->pos < f->end)
        return f->buf[f->pos++];
    unsigned char c;
    return read_bytes(&c, 1, f) ? c : EOF;
}

int fgetc(FILE *f) {
    size_t pos = f->pos;
    if (f->orientation < 0 && !f->pushed && !f->writing && pos < f->end) {
        f->pos = pos + 1;
        return f->buf[pos];
    }
    if (fwide(f, -1) > 0)
        return EOF;
    return next_byte(f);
}

int getc(FILE *f) { return fgetc(f); }
int getchar(void) { return fgetc(stdin); }

int ungetc(int c, FILE *f) {
    if (c == EOF || fwide(f, -1) > 0 ||
        f->pushed == sizeof(f->push) || start_read(f) == EOF)
        return EOF;
    f->eof = false;
    f->push[f->pushed++] = (unsigned char)c;
    return (unsigned char)c;
}

char *fgets(char *s, int size, FILE *f) {
    if (size <= 0 || (size > 1 && fwide(f, -1) > 0))
        return NULL;
    int i = 0;
    while (i < size - 1) {
        int c = next_byte(f);
        if (c == EOF) {
            if (!i || f->error)
                return NULL;
            break;
        }
        s[i++] = (char)c;
        if (c == '\n')
            break;
    }
    s[i] = 0;
    return s;
}

ssize_t getdelim(char **line, size_t *cap, int sep, FILE *f) {
    if (!line || !cap)
        return fail(f, EINVAL);
    if (fwide(f, -1) > 0)
        return -1;
    size_t n = 0;
    for (;;) {
        if (n >= SSIZE_MAX)
            return fail(f, EOVERFLOW);
        if (!*line || n + 1 >= *cap) {
            size_t next = n < 128 ? 256 : 2 * (n + 1);
            char *p = realloc(*line, next);
            if (!p)
                return fail(f, ENOMEM);
            *line = p;
            *cap = next;
        }
        int c = next_byte(f);
        if (c == EOF) {
            if (!n)
                return -1;
            break;
        }
        (*line)[n++] = (char)c;
        if (c == (unsigned char)sep)
            break;
    }
    (*line)[n] = 0;
    return (ssize_t)n;
}

ssize_t getline(char **line, size_t *cap, FILE *f) {
    return getdelim(line, cap, '\n', f);
}

/* Keep pushed characters as UTF-8 bytes. This preserves byte positions
   for ftello, fgetpos and SEEK_CUR, including non-BMP characters. */
static void push_bytes(FILE *f, const char *bytes, size_t n) {
    while (n)
        f->push[f->pushed++] = (unsigned char)bytes[--n];
}

static wint_t next_wide(FILE *f) {
    /* Decode a whole scalar directly when the buffer contains it. */
    if (!f->pushed && !f->writing && f->pos < f->end) {
        const char *p = (const char *)f->buf + f->pos;
        if ((unsigned char)*p < 128) {
            f->pos++;
            return (wint_t)*p;
        }
        mbstate_t probe = {0};
        wchar_t wc;
        size_t k = mbrtowc(&wc, p, f->end - f->pos, &probe);
        if (k && k <= 4) {
            f->pos += k;
            return (wint_t)wc;
        }
    }
    int c = next_byte(f);
    if (c == EOF)
        return WEOF;
    if (c < 128)
        return (wint_t)c;

    char bytes[4];
    size_t n = 0;
    mbstate_t state = {0};
    for (;;) {
        wchar_t wc;
        bytes[n++] = (char)c;
        size_t status = mbrtowc(&wc, bytes + n - 1, 1, &state);
        if (status == (size_t)-1 ||
            (status == (size_t)-2 && n == sizeof bytes)) {
            fail(f, EILSEQ);
            return WEOF;
        }
        if (status != (size_t)-2)
            return (wint_t)wc;
        c = next_byte(f);
        if (c == EOF) {
            if (f->eof) {
                f->eof = false;
                fail(f, EILSEQ);
            } else {
                /* A nonblocking read can be retried after clearerr(). */
                push_bytes(f, bytes, n);
            }
            return WEOF;
        }
    }
}

wint_t fgetwc(FILE *f) {
    if (f->orientation <= 0 && fwide(f, 1) < 0)
        return WEOF;
    return next_wide(f);
}

wint_t getwc(FILE *f) { return fgetwc(f); }
wint_t getwchar(void) { return fgetwc(stdin); }

wint_t ungetwc(wint_t wc, FILE *f) {
    if (fwide(f, 1) < 0 || wc == WEOF || start_read(f) == EOF)
        return WEOF;
    char bytes[4];
    mbstate_t state = {0};
    size_t n = wcrtomb(bytes, (wchar_t)wc, &state);
    if (n > sizeof f->push - f->pushed)
        return WEOF;
    push_bytes(f, bytes, n);
    f->eof = false;
    return wc;
}

wchar_t *fgetws(wchar_t *s, int size, FILE *f) {
    if (size <= 0 || (size > 1 && fwide(f, 1) < 0))
        return NULL;
    int i = 0;
    while (i < size - 1) {
        wint_t c = next_wide(f);
        if (c == WEOF) {
            if (!i || f->error)
                return NULL;
            break;
        }
        s[i++] = (wchar_t)c;
        if (c == L'\n')
            break;
    }
    s[i] = 0;
    return s;
}

wint_t fputwc(wchar_t wc, FILE *f) {
    if (fwide(f, 1) < 0)
        return WEOF;
    char bytes[4];
    mbstate_t state = {0};
    size_t n = wcrtomb(bytes, wc, &state);
    if (n == (size_t)-1) {
        fail(f, EILSEQ);
        return WEOF;
    }
    return write_bytes(bytes, n, f) == n ? (wint_t)wc : WEOF;
}

wint_t putwc(wchar_t wc, FILE *f) { return fputwc(wc, f); }
wint_t putwchar(wchar_t wc) { return fputwc(wc, stdout); }

int fputws(const wchar_t *s, FILE *f) {
    if (fwide(f, 1) < 0)
        return EOF;
    char bytes[256];
    mbstate_t state = {0};
    while (s) {
        size_t n = wcsrtombs(bytes, &s, sizeof bytes, &state);
        if (n == (size_t)-1)
            return fail(f, EILSEQ);
        if (n && write_bytes(bytes, n, f) != n)
            return EOF;
    }
    return 0;
}

int fseeko(FILE *f, off_t offset, int whence) {
    if (f->writing) {
        if (drain(f) == EOF)
            return -1;
    } else if (whence == SEEK_CUR) {
        if (offset < LONG_MIN + unread(f)) {
            errno = EOVERFLOW;
            return -1;
        }
        offset -= unread(f);
    }
    if (lseek(f->fd, offset, whence) < 0)
        return -1;
    f->pos = f->end = f->pushed = 0;
    f->writing = f->eof = false;
    return 0;
}

off_t ftello(FILE *f) {
    int whence = f->writing && f->end && (f->flags & O_APPEND)
                     ? SEEK_END : SEEK_CUR;
    off_t pos = lseek(f->fd, 0, whence);
    if (pos < 0)
        return -1;
    if (!f->writing)
        return pos - unread(f);
    if (f->end > (size_t)(LONG_MAX - pos)) {
        errno = EOVERFLOW;
        return -1;
    }
    return pos + (off_t)f->end;
}

int fseek(FILE *f, long off, int whence) { return fseeko(f, off, whence); }
long ftell(FILE *f) { return ftello(f); }

int fgetpos(FILE *f, fpos_t *pos) {
    off_t off = ftello(f);
    if (off < 0)
        return -1;
    memset(pos, 0, sizeof *pos);
    pos->__pos = off;
    return 0;
}

int fsetpos(FILE *f, const fpos_t *pos) {
    return fseeko(f, pos->__pos, SEEK_SET);
}

void rewind(FILE *f) {
    fseeko(f, 0, SEEK_SET);
    clearerr(f);
}

void clearerr(FILE *f) { f->error = f->eof = false; }
int feof(FILE *f) { return f->eof; }
int ferror(FILE *f) { return f->error; }

int fileno(FILE *f) {
    if (f->fd < 0)
        errno = EBADF;
    return f->fd;
}

void perror(const char *s) {
    int value = errno;
    if (s && *s) {
        fputs(s, stderr);
        fputs(": ", stderr);
    }
    fputs(strerror(value), stderr);
    fputc('\n', stderr);
    errno = value;
}

int setvbuf(FILE *f, char *buf, int mode, size_t n) {
    if (mode != _IOFBF && mode != _IOLBF && mode != _IONBF) {
        errno = EINVAL;
        return -1;
    }
    if (fflush(f) == EOF || f->end != 0)
        return -1;
    bool owned = false;
    if (mode == _IONBF) {
        buf = NULL;
        n = 0;
    } else {
        if (!n) {
            n = BUFSIZ;
            buf = NULL;
        }
        if (n > SSIZE_MAX - sizeof f->push) {
            errno = EINVAL;
            return -1;
        }
        if (!buf) {
            buf = malloc(n);
            if (!buf)
                return -1;
            owned = true;
        }
    }
    if (f->own_buf)
        free(f->buf);
    f->own_buf = owned;
    f->buf = (unsigned char *)buf;
    f->cap = n;
    f->mode = mode;
    return 0;
}

void setbuffer(FILE *f, char *buf, size_t n) {
    setvbuf(f, buf, buf ? _IOFBF : _IONBF, n);
}
void setbuf(FILE *f, char *buf) { setbuffer(f, buf, BUFSIZ); }
void setlinebuf(FILE *f) { setvbuf(f, NULL, _IOLBF, BUFSIZ); }

static int parse_mode(const char *mode) {
    int flags;
    if (*mode == 'r')
        flags = O_RDONLY;
    else if (*mode == 'w')
        flags = O_WRONLY | O_CREAT | O_TRUNC;
    else if (*mode == 'a')
        flags = O_WRONLY | O_CREAT | O_APPEND;
    else {
        errno = EINVAL;
        return -1;
    }
    for (mode++; *mode; mode++) {
        if (*mode == '+')
            flags = (flags & ~O_ACCMODE) | O_RDWR;
        else if (*mode == 'x')
            flags |= O_EXCL;
        else if (*mode == 'e')
            flags |= O_CLOEXEC;
        else if (*mode != 'b') {
            errno = EINVAL;
            return -1;
        }
    }
    return flags;
}

static FILE *wrap_file(int fd, int flags) {
    FILE *f = calloc(1, sizeof *f);
    if (!f)
        return NULL;
    f->fd = fd;
    f->flags = flags;
    f->buf = malloc(BUFSIZ);
    if (f->buf) {
        f->own_buf = true;
        f->cap = BUFSIZ;
        f->mode = -1;
    } else {
        f->mode = _IONBF;
    }
    f->next = streams;
    streams = f;
    return f;
}

static int open_stream(const char *path, int flags) {
    int fd = open(path, flags, 0666);
    if (fd >= 0 && (flags & O_APPEND) && (flags & O_ACCMODE) == O_WRONLY)
        lseek(fd, 0, SEEK_END);
    return fd;
}

FILE *fdopen(int fd, const char *mode) {
    int flags = parse_mode(mode);
    if (flags < 0)
        return NULL;
    int old = fcntl(fd, F_GETFL);
    if (old < 0)
        return NULL;
    if ((old & O_ACCMODE) != O_RDWR &&
        (old & O_ACCMODE) != (flags & O_ACCMODE)) {
        errno = EINVAL;
        return NULL;
    }
    if ((flags & O_APPEND) && !(old & O_APPEND) &&
        fcntl(fd, F_SETFL, old | O_APPEND) < 0)
        return NULL;
    return wrap_file(fd, flags | (old & O_APPEND));
}

FILE *fopen(const char *path, const char *mode) {
    int flags = parse_mode(mode);
    if (flags < 0)
        return NULL;
    int fd = open_stream(path, flags);
    if (fd < 0)
        return NULL;
    FILE *f = wrap_file(fd, flags);
    if (!f)
        close(fd);
    return f;
}

/* Wrap the parent endpoint before forking so allocation failure cannot
   leave a shell running. Existing popen descriptors belong to the parent
   only, especially any write ends that keep a reader waiting for EOF. */
FILE *popen(const char *command, const char *mode) {
    if ((*mode != 'r' && *mode != 'w') || (mode[1] && strcmp(mode + 1, "e"))) {
        errno = EINVAL;
        return NULL;
    }
    int fds[2];
    if (pipe(fds) < 0)
        return NULL;
    int wr = *mode == 'w';
    int fd = fds[wr], other = fds[!wr];
    FILE *f = wrap_file(fd, wr ? O_WRONLY : O_RDONLY);
    if (!f || (mode[1] && fcntl(fd, F_SETFD, FD_CLOEXEC) < 0))
        goto fail;
    pid_t pid = fork();
    if (pid < 0)
        goto fail;
    if (!pid) {
        close(fd);
        for (FILE *s = streams; s; s = s->next)
            if (s->child)
                close(s->fd);
        int target = wr ? STDIN_FILENO : STDOUT_FILENO;
        if (other != target) {
            if (dup2(other, target) < 0)
                _exit(127);
            close(other);
        }
        exec_shell(command);
    }
    close(other);
    f->child = pid;
    return f;

fail: {
    int saved = errno;
    close(other);
    if (f)
        fclose(f);
    else
        close(fd);
    errno = saved;
    return NULL;
}
}

static int close_stream(FILE *f) {
    pid_t child = f->child;
    int result = f->writing ? drain(f) : 0;
    if (close(f->fd) < 0)
        result = EOF;
    if (f->own_buf)
        free(f->buf);
    if (f == &in || f == &out || f == &err) {
        f->fd = -1;
        f->writing = f->own_buf = false;
        f->orientation = 0;
        f->buf = NULL;
        f->mode = _IONBF;
        f->cap = f->pos = f->end = f->pushed = 0;
    } else {
        FILE **link = &streams;
        while (*link != f)
            link = &(*link)->next;
        *link = f->next;
        free(f);
    }
    if (!child)
        return result;
    int saved = errno;
    int status = wait_command(child);
    if (result == EOF) {
        errno = saved;
        return -1;
    }
    return status;
}

int fclose(FILE *f) {
    return close_stream(f) < 0 ? EOF : 0;
}

int pclose(FILE *f) {
    if (!f->child) {
        errno = EINVAL;
        return -1;
    }
    return close_stream(f);
}

FILE *freopen(const char *path, const char *mode, FILE *f) {
    int flags = parse_mode(mode);
    if (flags < 0 || (!path && f->fd < 0)) {
        fclose(f);
        errno = EINVAL;
        return NULL;
    }
    /* Linux permits reopening the current stream with different access
       permissions through its descriptor, including after unlink(). */
    char fdpath[32];
    if (!path) {
        char *p = fdpath + sizeof fdpath;
        *--p = 0;
        int x = f->fd;
        do {
            *--p = (char)('0' + x % 10);
            x /= 10;
        } while (x);
        size_t len = sizeof("/proc/self/fd/") - 1;
        path = memcpy(p - len, "/proc/self/fd/", len);
    }
    if (f->writing)
        drain(f);
    f->writing = false;
    int fd = open_stream(path, flags);
    /* Keep the original descriptor so freopen(..., stdout) redirects
       STDOUT_FILENO as well as writes through the FILE object. */
    if (fd >= 0 && f->fd >= 0 && f->fd != fd) {
        int old = fd;
        fd = dup3(old, f->fd, flags & O_CLOEXEC);
        int saved = errno;
        close(old);
        errno = saved;
    }
    if (fd < 0) {
        int saved = errno;
        fclose(f);
        errno = saved;
        return NULL;
    }
    f->fd = fd;
    f->flags = flags;
    f->orientation = 0;
    f->end = f->pos = f->pushed = 0;
    clearerr(f);
    return f;
}

/* ISO tmpnam can only test availability at the instant of this call.
   Use mkstemp for atomic creation when another process can race the open. */
char *tmpnam(char *dest) {
    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
    static char buffer[L_tmpnam];
    static unsigned sequence;
    char name[L_tmpnam] = P_tmpdir "/";
    const size_t start = sizeof(P_tmpdir "/") - 1;
    _Static_assert(sizeof(P_tmpdir "/") + 14 <= L_tmpnam, "short tmpnam buffer");
    _Static_assert(TMP_MAX <= (1 << 18), "short tmpnam counter");
    struct stat st;
    int saved = errno;
    for (int attempt = 0; attempt < 128; attempt++) {
        unsigned char random[11];
        if (getentropy(random, sizeof random) < 0)
            return NULL;
        for (size_t i = 0; i < sizeof random; i++)
            name[start + i] = alphabet[random[i] & 63];
        /* Guarantee distinct names for TMP_MAX calls within this process. */
        for (int i = 0; i < 3; i++)
            name[start + sizeof random + i] = alphabet[(sequence >> (6 * i)) & 63];
        if (lstat(name, &st) == 0)
            continue;
        if (errno != ENOENT)
            return NULL;
        sequence++;
        errno = saved;
        return strcpy(dest ? dest : buffer, name);
    }
    errno = EEXIST;
    return NULL;
}

FILE *tmpfile(void) {
    int fd = open(P_tmpdir, O_TMPFILE | O_RDWR, 0600);
    if (fd < 0) {
        char path[] = P_tmpdir "/haya.XXXXXX";
        fd = mkstemp(path);
        if (fd < 0)
            return NULL;
        if (unlink(path) < 0) {
            close(fd);
            return NULL;
        }
    }
    FILE *f = wrap_file(fd, O_RDWR);
    if (!f)
        close(fd);
    return f;
}

int remove(const char *path) {
    if (!unlink(path))
        return 0;
    return errno == EISDIR ? rmdir(path) : -1;
}

/* No locking is necessary in this single-threaded runtime. */
void flockfile(FILE *f) { (void)f; }
int ftrylockfile(FILE *f) { (void)f; return 0; }
void funlockfile(FILE *f) { (void)f; }
int getc_unlocked(FILE *f) { return fgetc(f); }
int getchar_unlocked(void) { return getchar(); }
int putc_unlocked(int c, FILE *f) { return fputc(c, f); }
int putchar_unlocked(int c) { return putchar(c); }
int fgetc_unlocked(FILE *f) { return fgetc(f); }
int fputc_unlocked(int c, FILE *f) { return fputc(c, f); }
char *fgets_unlocked(char *s, int n, FILE *f) { return fgets(s, n, f); }
int fputs_unlocked(const char *s, FILE *f) { return fputs(s, f); }
size_t fread_unlocked(void *p, size_t n, size_t c, FILE *f) {
    return fread(p, n, c, f);
}
size_t fwrite_unlocked(const void *p, size_t n, size_t c, FILE *f) {
    return fwrite(p, n, c, f);
}
int fflush_unlocked(FILE *f) { return fflush(f); }
void clearerr_unlocked(FILE *f) { clearerr(f); }
int feof_unlocked(FILE *f) { return feof(f); }
int ferror_unlocked(FILE *f) { return ferror(f); }
int fileno_unlocked(FILE *f) { return fileno(f); }
