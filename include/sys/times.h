#ifndef HAYA_SYS_TIMES_H
#define HAYA_SYS_TIMES_H

#include <__haya_types.h>
struct tms { clock_t tms_utime, tms_stime, tms_cutime, tms_cstime; };
clock_t times(struct tms *);

#endif
