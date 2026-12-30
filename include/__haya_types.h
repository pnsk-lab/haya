#ifndef __HAYA_TYPES_H
#define __HAYA_TYPES_H

/* Types shared by the hosted headers for the Linux x86-64 LP64 ABI. */
#include <stddef.h>

typedef long ssize_t;
typedef long off_t;
typedef long time_t;
typedef long clock_t;
typedef long suseconds_t;
typedef unsigned int useconds_t;
typedef int clockid_t;
typedef void *timer_t;
typedef int pid_t;
typedef unsigned int id_t;
typedef unsigned int uid_t;
typedef unsigned int gid_t;
typedef unsigned int mode_t;
typedef unsigned int socklen_t;

struct timespec { time_t tv_sec; long tv_nsec; };
struct timeval { time_t tv_sec; suseconds_t tv_usec; };
typedef struct { unsigned long __words[16]; } sigset_t;

typedef struct _IO_FILE FILE;
typedef struct __locale_struct *locale_t;
typedef unsigned int wint_t;
typedef struct { int __count; unsigned int __data; } mbstate_t;

#endif
