#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

static int dots(const struct dirent *e) {
    return !strcmp(e->d_name, ".") || !strcmp(e->d_name, "..");
}

int main(void) {
    CHECK(unsetenv("POSIXLY_CORRECT") == 0);
    int flag = 0, i = -1;
    struct option opts[] = {
        {"count", required_argument, NULL, 'n'},
        {"color", optional_argument, &flag, 42},
        {NULL, 0, NULL, 0}
    };
    char *args[] = {"test", "file", "-ab", "v", "--coun=9", "--color", "--", "-z", NULL};
    optind = opterr = 0;
    CHECK(getopt_long(8, args, "ab:", opts, &i) == 'a');
    CHECK(getopt_long(8, args, "ab:", opts, &i) == 'b' && !strcmp(optarg, "v"));
    CHECK(getopt_long(8, args, "ab:", opts, &i) == 'n' && i == 0 && !strcmp(optarg, "9"));
    CHECK(getopt_long(8, args, "ab:", opts, &i) == 0 && i == 1 && flag == 42 && !optarg);
    CHECK(getopt_long(8, args, "ab:", opts, &i) == -1 && optind == 6);
    CHECK(!strcmp(args[6], "file") && !strcmp(args[7], "-z"));
    char *single[] = {"test", "-count=12", "-o", NULL};
    optind = 0;
    CHECK(getopt_long_only(3, single, ":o:", opts, NULL) == 'n' && !strcmp(optarg, "12"));
    CHECK(getopt(3, single, ":o:") == ':' && optopt == 'o');

    char *named[] = {"test", "--co", "-W", "count=22", NULL};
    optind = 0;
    CHECK(getopt_long(4, named, "W;", opts, NULL) == '?' && optopt == 0);
    CHECK(getopt_long(4, named, "W;", opts, NULL) == 'n' && !strcmp(optarg, "22"));

    int fd = open(".", O_RDONLY | O_DIRECTORY);
    CHECK(fd >= 0);
    DIR *d = fdopendir(fd);
    CHECK(d && dirfd(d) == fd && readdir(d));
    long mark = telldir(d);
    struct dirent *e = readdir(d);
    CHECK(e);
    char name[256];
    strcpy(name, e->d_name);
    seekdir(d, mark);
    e = readdir(d);
    CHECK(e && !strcmp(name, e->d_name));
    rewinddir(d);
    int seen = 0;
    errno = 0;
    while ((e = readdir(d))) seen += dots(e);
    CHECK(errno == 0 && seen == 2 && closedir(d) == 0);
    CHECK(fcntl(fd, F_GETFD) == -1 && errno == EBADF);

    struct dirent **list;
    CHECK(scandir(".", &list, dots, alphasort) == 2);
    CHECK(!strcmp(list[0]->d_name, ".") && !strcmp(list[1]->d_name, ".."));
    free(list[0]);
    free(list[1]);
    free(list);
    return 0;
}
