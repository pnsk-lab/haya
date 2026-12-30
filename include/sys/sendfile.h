#ifndef HAYA_SYS_SENDFILE_H
#define HAYA_SYS_SENDFILE_H

#include <__haya_types.h>
ssize_t sendfile(int, int, off_t *, size_t);
#define sendfile64 sendfile

#endif
