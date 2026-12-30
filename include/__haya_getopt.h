#ifndef HAYA_GETOPT_CORE_H
#define HAYA_GETOPT_CORE_H

extern char *optarg;
extern int optind, opterr, optopt;
int getopt(int, char *const [], const char *);

#endif
