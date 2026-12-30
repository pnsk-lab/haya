#ifndef __HAYA_LIMITS_H
#define __HAYA_LIMITS_H

/* Target integer limits and the maximum glibc multibyte length. */
#define CHAR_BIT 8
#define MB_LEN_MAX 16
#define SCHAR_MIN (-127 - 1)
#define SCHAR_MAX 127
#define UCHAR_MAX 255
#ifdef __CHAR_UNSIGNED__
#define CHAR_MIN 0
#define CHAR_MAX UCHAR_MAX
#else
#define CHAR_MIN SCHAR_MIN
#define CHAR_MAX SCHAR_MAX
#endif
#define SHRT_MIN (-32767 - 1)
#define SHRT_MAX 32767
#define USHRT_MAX 65535
#define INT_MIN (-2147483647 - 1)
#define INT_MAX 2147483647
#define UINT_MAX 4294967295U
#define LONG_MIN (-LONG_MAX - 1L)
#define LONG_MAX __LONG_MAX__
#define ULONG_MAX (2UL * LONG_MAX + 1UL)
#define LLONG_MIN (-9223372036854775807LL - 1LL)
#define LLONG_MAX 9223372036854775807LL
#define ULLONG_MAX 18446744073709551615ULL

/* Common POSIX and Linux limits. */
#define LONG_BIT __LONG_WIDTH__
#define WORD_BIT 32
#define PATH_MAX 4096
#define NAME_MAX 255
#define HOST_NAME_MAX 64
#define LOGIN_NAME_MAX 256
#define TTY_NAME_MAX 32
#define PIPE_BUF 4096
#define MAX_CANON 255
#define MAX_INPUT 255
#define NGROUPS_MAX 65536
#define IOV_MAX 1024
#define SSIZE_MAX LONG_MAX
#define PTHREAD_DESTRUCTOR_ITERATIONS 4
#define PTHREAD_KEYS_MAX 1024
#define PTHREAD_STACK_MIN 16384
#define _POSIX_PATH_MAX 256
#define _POSIX_NAME_MAX 14
#define _POSIX_OPEN_MAX 20

#endif
