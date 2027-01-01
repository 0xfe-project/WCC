#ifndef _WCC_DARWIN_SYS_PARAM_H
#define _WCC_DARWIN_SYS_PARAM_H

#include <limits.h>
#include <sys/types.h>

#define NBBY           8
#define DEV_BSIZE      512
#define MAXPATHLEN     PATH_MAX
#define MAXHOSTNAMELEN 256
#define MAXSYMLINKS    32
#define NOFILE         256

#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif

#define howmany(x, y) (((x) % (y)) == 0 ? (x) / (y) : (x) / (y) + 1)
#define roundup(x, y) ((((x) + ((y) - 1)) / (y)) * (y))
#define powerof2(x)   ((((x) - 1) & (x)) == 0)

#endif
