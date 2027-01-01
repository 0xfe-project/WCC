#ifndef _WCC_DARWIN_TIME_H
#define _WCC_DARWIN_TIME_H

#include <stddef.h>
#include <bits/timespec.h>

typedef unsigned long clock_t;

struct tm {
  int tm_sec;
  int tm_min;
  int tm_hour;
  int tm_mday;
  int tm_mon;
  int tm_year;
  int tm_wday;
  int tm_yday;
  int tm_isdst;
  long tm_gmtoff;
  char *tm_zone;
};

#define CLOCKS_PER_SEC ((clock_t)1000000)

typedef enum {
  _CLOCK_REALTIME = 0,
  _CLOCK_MONOTONIC_RAW = 4,
  _CLOCK_MONOTONIC_RAW_APPROX = 5,
  _CLOCK_MONOTONIC = 6,
  _CLOCK_UPTIME_RAW = 8,
  _CLOCK_UPTIME_RAW_APPROX = 9,
  _CLOCK_PROCESS_CPUTIME_ID = 12,
  _CLOCK_THREAD_CPUTIME_ID = 16
} clockid_t;

#define CLOCK_REALTIME             _CLOCK_REALTIME
#define CLOCK_MONOTONIC_RAW        _CLOCK_MONOTONIC_RAW
#define CLOCK_MONOTONIC_RAW_APPROX _CLOCK_MONOTONIC_RAW_APPROX
#define CLOCK_MONOTONIC            _CLOCK_MONOTONIC
#define CLOCK_UPTIME_RAW           _CLOCK_UPTIME_RAW
#define CLOCK_UPTIME_RAW_APPROX    _CLOCK_UPTIME_RAW_APPROX
#define CLOCK_PROCESS_CPUTIME_ID   _CLOCK_PROCESS_CPUTIME_ID
#define CLOCK_THREAD_CPUTIME_ID    _CLOCK_THREAD_CPUTIME_ID

#define TIME_UTC 1

extern char *tzname[];
extern long timezone;
extern int daylight;
extern int getdate_err;

clock_t clock(void);
double difftime(time_t end, time_t start);
time_t mktime(struct tm *tm);
time_t timegm(struct tm *tm);
time_t timelocal(struct tm *tm);
time_t time(time_t *now);
int timespec_get(struct timespec *ts, int base);

char *asctime(const struct tm *tm);
char *asctime_r(const struct tm *restrict tm, char *restrict buf);
char *ctime(const time_t *clock);
char *ctime_r(const time_t *clock, char *buf);
struct tm *gmtime(const time_t *clock);
struct tm *gmtime_r(const time_t *restrict clock, struct tm *restrict result);
struct tm *localtime(const time_t *clock);
struct tm *localtime_r(const time_t *restrict clock, struct tm *restrict result);
size_t strftime(char *restrict s, size_t max, const char *restrict format,
                const struct tm *restrict tm);
char *strptime(const char *restrict s, const char *restrict format, struct tm *restrict tm);

int clock_getres(clockid_t id, struct timespec *res);
int clock_gettime(clockid_t id, struct timespec *ts);
int clock_settime(clockid_t id, const struct timespec *ts);
unsigned long long clock_gettime_nsec_np(clockid_t id);
int nanosleep(const struct timespec *request, struct timespec *remain);
void tzset(void);

#endif
