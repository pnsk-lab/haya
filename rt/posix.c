/* Argument scanning and buffered Linux directory streams for static programs. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

char *optarg;
int optind = 1, opterr = 1, optopt = '?';

static char *cluster;
static int first, last;

static void reverse(char **v, int begin, int end) {
    while (begin < --end) {
        char *tmp = v[begin];
        v[begin++] = v[end];
        v[end] = tmp;
    }
}

/* Rotate [operands][options] into [options][operands] without scratch space.
   The whole argument of an option moves with it, even when separate. */
static void reorder(char **v) {
    if (first < last && last < optind) {
        reverse(v, first, last);
        reverse(v, last, optind);
        reverse(v, first, optind);
    }
    first += optind - last;
    last = optind;
}

/* A full spelling overrides any ambiguous prefixes seen earlier. */
static int lookup_option(const struct option *opts, const char *name, int only) {
    size_t n = strcspn(name, "=");
    int match = -1;
    for (int i = 0; opts[i].name; ++i) {
        if (strncmp(opts[i].name, name, n)) continue;
        if (!opts[i].name[n]) return i;
        if (match == -1)
            match = i;
        else if (match >= 0 && (only || opts[i].flag != opts[match].flag ||
                 opts[i].val != opts[match].val || opts[i].has_arg != opts[match].has_arg))
            match = -2;
    }
    return match;
}

static int long_value(int argc, char *const argv[], const char *s, const struct option *opts,
                      int *index, char *arg, int i) {
    int report = opterr && *s != ':';
    if (i < 0) {
        if (report) fprintf(stderr, "%s: %s option '%s'\n", argv[0],
                            i == -1 ? "unknown" : "ambiguous", arg);
        optopt = 0;
        return '?';
    }
    const struct option *o = &opts[i];
    char *eq = strchr(arg, '=');
    if (eq && !o->has_arg) {
        if (report) fprintf(stderr, "%s: option '%s' takes no argument\n", argv[0], arg);
        optopt = o->val;
        return '?';
    }
    if (eq) optarg = eq + 1;
    else if (o->has_arg == required_argument) {
        if (optind == argc) {
            if (report) fprintf(stderr, "%s: option '%s' requires an argument\n", argv[0], arg);
            optopt = o->val;
            return *s == ':' ? ':' : '?';
        }
        optarg = argv[optind++];
    }
    if (index) *index = i;
    if (!o->flag) return o->val;
    *o->flag = o->val;
    return 0;
}

static int scan_options(int argc, char *const argv[], const char *s,
                        const struct option *opts, int *index, int only) {
    static int strict;
    optarg = NULL;
    if (!first || optind < last || optind < 1) {
        if (optind < 1) optind = 1;
        first = last = optind;
        cluster = NULL;
        strict = getenv("POSIXLY_CORRECT") != NULL;
    }
    int mode = (*s == '+' || *s == '-') ? *s++ : strict ? '+' : 0;
    int report = opterr && *s != ':';
    if (!cluster) {
        if (!mode) {
            reorder((char **)argv);
            while (optind < argc && (argv[optind][0] != '-' || !argv[optind][1])) ++optind;
            last = optind;
        }
        if (optind >= argc) {
            if (!mode) optind = first;
            return -1;
        }
        char *arg = argv[optind];
        if (arg[0] != '-' || !arg[1]) {
            if (mode != '-') return -1;
            optarg = argv[optind++];
            return 1;
        }
        if (!strcmp(arg, "--")) {
            ++optind;
            if (!mode) {
                reorder((char **)argv);
                optind = first;
            }
            return -1;
        }

        int two = arg[1] == '-';
        int short_ok = !two && strchr(s, arg[1]) != NULL;
        if (opts && (two || (only && (arg[2] || !short_ok)))) {
            int i = lookup_option(opts, arg + 1 + two, only);
            if (i != -1 || !short_ok) {
                ++optind;
                return long_value(argc, argv, s, opts, index, arg, i);
            }
        }
        cluster = arg + 1;
    }
    int c = (unsigned char)*cluster++;
    if (!*cluster) {
        cluster = NULL;
        ++optind;
    }
    const char *rule = strchr(s, c);
    if (!rule || c == ':' || c == ';') {
        if (report) fprintf(stderr, "%s: invalid option '-%c'\n", argv[0], c);
        optopt = c;
        return '?';
    }
    /* GNU W; sends the argument of -W through long option lookup. */
    int via_w = opts && c == 'W' && rule[1] == ';';
    if (rule[1] == ':' || via_w) {
        if (cluster) {
            optarg = cluster;
            cluster = NULL;
            ++optind;
        } else if (via_w || rule[2] != ':') {
            if (optind == argc) {
                if (report) fprintf(stderr, "%s: option '-%c' requires an argument\n", argv[0], c);
                optopt = c;
                return *s == ':' ? ':' : '?';
            }
            optarg = argv[optind++];
        }
    }
    if (via_w) {
        char *arg = optarg;
        optarg = NULL;
        return long_value(argc, argv, s, opts, index, arg, lookup_option(opts, arg, only));
    }
    return c;
}

int getopt(int n, char *const v[], const char *s) {
    return scan_options(n, v, s, NULL, NULL, 0);
}

int getopt_long(int n, char *const v[], const char *s, const struct option *o, int *i) {
    return scan_options(n, v, s, o, i, 0);
}

int getopt_long_only(int n, char *const v[], const char *s, const struct option *o, int *i) {
    return scan_options(n, v, s, o, i, 1);
}

struct __haya_dir {
    int fd;
    size_t pos, len;
    off_t cookie;
    struct dirent entry;
    unsigned char data[8192];
};

static DIR *new_dir(int fd) {
    DIR *d = malloc(sizeof *d);
    if (!d) return NULL;
    d->fd = fd;
    d->pos = d->len = d->cookie = 0;
    return d;
}

DIR *opendir(const char *path) {
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return NULL;
    DIR *d = new_dir(fd);
    if (!d) {
        int saved = errno;
        close(fd);
        errno = saved;
    }
    return d;
}

DIR *fdopendir(int fd) {
    struct stat st;
    if (fstat(fd, &st) < 0) return NULL;
    if (!S_ISDIR(st.st_mode)) { errno = ENOTDIR; return NULL; }
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0) return NULL;
    if ((flags & O_PATH) || (flags & O_ACCMODE) == O_WRONLY) { errno = EBADF; return NULL; }
    DIR *d = new_dir(fd);
    if (d && fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        free(d);
        return NULL;
    }
    return d;
}

int closedir(DIR *d) {
    int fd = d->fd;
    free(d);
    return close(fd);
}

int dirfd(DIR *d) { return d->fd; }
long telldir(DIR *d) { return d->cookie; }

void seekdir(DIR *d, long cookie) {
    if (lseek(d->fd, cookie, SEEK_SET) >= 0) {
        d->cookie = cookie;
        d->len = d->pos = 0;
    }
}

void rewinddir(DIR *d) { seekdir(d, 0); }

struct dirent *readdir(DIR *d) {
    if (d->pos == d->len) {
        long n = syscall(SYS_getdents64, d->fd, d->data, sizeof d->data);
        if (n <= 0) {
            /* A directory unlinked during iteration is exhausted. */
            if (n < 0 && n != -ENOENT) errno = (int)-n;
            return NULL;
        }
        d->len = n;
        d->pos = 0;
    }
    /* Linux records have the public offsets but omit unused name bytes. */
    size_t header = offsetof(struct dirent, d_name);
    size_t left = d->len - d->pos;
    unsigned char *p = d->data + d->pos;
    unsigned short len = 0;
    if (left >= header)
        memcpy(&len, p + offsetof(struct dirent, d_reclen), sizeof len);
    if (len <= header || len > left || !memchr(p + header, 0, len - header)) {
        d->pos = d->len;
        errno = EIO;
        return NULL;
    }
    d->pos += len;
    if (len > sizeof d->entry) { errno = ENAMETOOLONG; return NULL; }
    memcpy(&d->entry, p, len);
    d->cookie = d->entry.d_off;
    return &d->entry;
}

int readdir_r(DIR *d, struct dirent *entry, struct dirent **result) {
    int saved = errno;
    errno = 0;
    struct dirent *e = readdir(d);
    if (e) memcpy(entry, e, e->d_reclen);
    *result = e ? entry : NULL;
    int error = errno;
    errno = saved;
    return error;
}

int alphasort(const struct dirent **a, const struct dirent **b) {
    return strcoll((*a)->d_name, (*b)->d_name);
}

int versionsort(const struct dirent **a, const struct dirent **b) {
    return strverscmp((*a)->d_name, (*b)->d_name);
}

typedef int (*DirCompare)(const struct dirent **, const struct dirent **);

static int by_entry(const void *a, const void *b, void *cmp) {
    const struct dirent *x = *(struct dirent *const *)a;
    const struct dirent *y = *(struct dirent *const *)b;
    return (*(DirCompare *)cmp)(&x, &y);
}

int scandir(const char *path, struct dirent ***out, int (*filter)(const struct dirent *),
            DirCompare cmp) {
    int saved = errno;
    DIR *d = opendir(path);
    if (!d) return -1;
    struct dirent **list = NULL;
    int n = 0;
    size_t cap = 0;
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(d);
        if (!e) break;
        if (filter && !filter(e)) continue;
        if (n == INT_MAX) { errno = EOVERFLOW; break; }
        if ((size_t)n == cap) {
            cap = cap ? cap * 2 : 16;
            void *p = reallocarray(list, cap, sizeof *list);
            if (!p) break;
            list = p;
        }
        list[n] = malloc(sizeof *e);
        if (!list[n]) break;
        memcpy(list[n++], e, e->d_reclen);
    }
    int error = errno;
    closedir(d);
    if (error) {
        while (n) free(list[--n]);
        free(list);
        errno = error;
        return -1;
    }
    if (cmp && n > 1) qsort_r(list, n, sizeof *list, by_entry, &cmp);
    *out = list;
    errno = saved;
    return n;
}
