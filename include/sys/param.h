#ifndef HAYA_SYS_PARAM_H
#define HAYA_SYS_PARAM_H

#include <limits.h>
#include <sys/types.h>
#include <endian.h>

#define MAXPATHLEN PATH_MAX
#define MAXHOSTNAMELEN HOST_NAME_MAX
#define MAXSYMLINKS 20
#define NBBY CHAR_BIT
#define DEV_BSIZE 512
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#define MAX(a,b) ((a) > (b) ? (a) : (b))
#define howmany(n,d) (((n) + (d) - 1) / (d))
#define roundup(n,d) (howmany(n,d) * (d))
#define powerof2(n) ((((n) - 1) & (n)) == 0)

#endif
