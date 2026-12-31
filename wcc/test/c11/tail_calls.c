#include <stdint.h>

extern int printf(const char *, ...);

typedef struct { int64_t f[2]; } Pair;
typedef struct { double x, y; } Point;
typedef struct { int64_t f[7]; } Wide;
typedef int64_t (*Step)(int64_t, int64_t);

static int odd(int n);
static int even(int n) {
  if (!n) return 1;
  __attribute__((musttail)) return odd(n - 1);
}
static int odd(int n) {
  if (!n) return 0;
  __attribute__((musttail)) return even(n - 1);
}

static int64_t down(int64_t n, int64_t acc);
static int64_t up(int64_t n, int64_t acc) {
  Step next = n & 1 ? down : up;
  if (n <= 0) return acc;
  __attribute__((musttail)) return next(n - 1, acc + n);
}
static int64_t down(int64_t n, int64_t acc) {
  Step next = n & 2 ? down : up;
  if (n <= 0) return -acc;
  __attribute__((musttail)) return next(n - 1, acc ^ n);
}

static Pair swapped(int64_t n, Pair p) {
  if (!n) return p;
  Pair q = {{p.f[1] + 1, p.f[0]}};
  __attribute__((musttail)) return swapped(n - 1, q);
}

static Point spiral(int n, Point p, float scale) {
  if (!n) return p;
  Point q = {p.y * scale, p.x + 0.5};
  __attribute__((musttail)) return spiral(n - 1, q, scale);
}

static Wide filled(int64_t n, int64_t seed) {
  if (!n) return (Wide){{seed, 1, 2, 3, 4, 5, seed * 3}};
  __attribute__((musttail)) return filled(n - 1, (seed ^ n) + 3);
}

static void counted(int64_t *cell, int n) {
  if (!n) return;
  ++*cell;
  __attribute__((musttail)) return counted(cell, n - 1);
}

static int8_t narrow(int8_t n, uint16_t m) {
  if (m < 3) return n;
  __attribute__((musttail)) return narrow((int8_t)(n * 3), (uint16_t)(m - 1));
}

static int64_t rotated(int64_t a, int64_t b, int64_t c, int64_t d, double x, double y, int n) {
  if (!n) return a * 1000 + b * 100 + c * 10 + d + (int64_t)(x * 8 - y);
  __attribute__((musttail)) return rotated(d, a, b, c, y, x, n - 1);
}

int puts(const char *);
static int said(const char *s) {
  __attribute__((musttail)) return (puts(s));
}

int main(void) {
  printf("%d %d\n", even(20000001), odd(20000001));
  printf("%lld\n", (long long)up(10000000, 1));
  Pair p = swapped(10000001, (Pair){{5, 9}});
  printf("%lld %lld\n", (long long)p.f[0], (long long)p.f[1]);
  Point q = spiral(10000001, (Point){1, 2}, 0.5f);
  printf("%.9g %.9g\n", q.x, q.y);
  Wide w = filled(10000000, 3);
  printf("%lld %lld %lld\n", (long long)w.f[0], (long long)w.f[5], (long long)w.f[6]);
  int64_t cell = 0;
  counted(&cell, 10000000);
  printf("%lld\n", (long long)cell);
  printf("%d\n", narrow(7, 60000));
  printf("%lld\n", (long long)rotated(1, 2, 3, 4, 5.5, 6.25, 10000003));
  return said("said") < 0;
}
