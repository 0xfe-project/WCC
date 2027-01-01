#ifndef _WCC_DARWIN_BITS_TIMESPEC_H
#define _WCC_DARWIN_BITS_TIMESPEC_H

typedef long time_t;

struct timespec {
  time_t tv_sec;
  long tv_nsec;
};

#endif
