#ifndef HAYA_SYS_UIO_H
#define HAYA_SYS_UIO_H

#include <__haya_types.h>

struct iovec { void *iov_base; size_t iov_len; };
#define UIO_MAXIOV 1024

ssize_t readv(int, const struct iovec *, int);
ssize_t writev(int, const struct iovec *, int);
ssize_t preadv(int, const struct iovec *, int, off_t);
ssize_t pwritev(int, const struct iovec *, int, off_t);
ssize_t preadv2(int, const struct iovec *, int, off_t, int);
ssize_t pwritev2(int, const struct iovec *, int, off_t, int);
#define preadv64 preadv
#define pwritev64 pwritev

#endif
