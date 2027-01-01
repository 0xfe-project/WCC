#ifndef _WCC_DARWIN_SYS_TIME_H
#define _WCC_DARWIN_SYS_TIME_H

#include <sys/types.h>
#include <time.h>

struct timezone {
  int tz_minuteswest;
  int tz_dsttime;
};

struct itimerval {
  struct timeval it_interval;
  struct timeval it_value;
};

#define ITIMER_REAL    0
#define ITIMER_VIRTUAL 1
#define ITIMER_PROF    2

#define timerclear(tv)        ((tv)->tv_sec = (tv)->tv_usec = 0)
#define timerisset(tv)        ((tv)->tv_sec || (tv)->tv_usec)
#define timercmp(a, b, op)    ((a)->tv_sec == (b)->tv_sec ? (a)->tv_usec op (b)->tv_usec : (a)->tv_sec op (b)->tv_sec)

int gettimeofday(struct timeval *restrict tv, void *restrict tz);
int settimeofday(const struct timeval *tv, const struct timezone *tz);
int getitimer(int which, struct itimerval *value);
int setitimer(int which, const struct itimerval *restrict value, struct itimerval *restrict old);
int utimes(const char *path, const struct timeval *times);
int futimes(int fd, const struct timeval *times);

#endif
