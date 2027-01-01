#ifndef _WCC_DARWIN_BITS_TIMEVAL_H
#define _WCC_DARWIN_BITS_TIMEVAL_H

typedef long time_t;
typedef int suseconds_t;

struct timeval {
  time_t tv_sec;
  suseconds_t tv_usec;
};

#endif
