#ifndef HAYA_UTIME_H
#define HAYA_UTIME_H

#include <__haya_types.h>
struct utimbuf { time_t actime, modtime; };
int utime(const char *, const struct utimbuf *);

#endif
