#include <stdarg.h>
#include "shared.h"

ALIGNED_OBJECTS(library)
int library_misalignment(void) { return MISALIGNMENT(library); }

int counter = 40;
static int twice(int x) { return x * 2; }
static int negated(int x) { return -x; }
const char *const names[3] = {"zero", "one", "two" + 1};
int (*const table[2])(int) = {twice, negated};
static char buffer[8] = "static";
static char *cursor = buffer + 2;

extern int emitted_once(int x);
extern int either_copy(int x);

int increment(int by) { return counter += by; }
unsigned char narrow(unsigned char a, signed char b, short c, _Bool d) { return a + b + c + d; }
struct pair make_pair(long a, long b) { return (struct pair){a, b}; }
struct quad make_quad(struct pair p, long c) { return (struct quad){{p.a, p.b, c, p.a + p.b + c}}; }
struct dozen make_dozen(struct quad q, int at) {
  struct dozen d = {{0}};
  for (int i = 0; i < 4; i++)
    d.f[at + i] = q.f[i];
  q.f[0] = -1;
  return d;
}
struct mixed make_mixed(struct floats f, struct mixed m) {
  return (struct mixed){f.f[0] + f.f[2], m.y + (int)f.f[1], m.z * m.x};
}
long many(int a, long b, short c, char d, float e, double f, int g, int h, long i, char j, short k,
          struct dozen l, struct pair m, int n) {
  l.f[0]++;
  return a + b * 2 + c * 3 + d * 5 + (long)(e * 7) + (long)(f * 11) + g * 13 + h * 17 + i * 19 +
         j * 23 + k * 29 + l.f[0] * 31 + l.f[11] * 37 + m.a * 41 + m.b * 43 + n * 47;
}
static int variadic_here(int count, ...) {
  va_list ap;
  va_start(ap, count);
  double total = 0;
  for (int i = 0; i < count; i++)
    total += i % 2 ? va_arg(ap, double) : va_arg(ap, int);
  va_end(ap);
  return (int)total;
}
int variadic(void) { return variadic_here(4, 1, 2.5, 3, 4.5); }
__attribute__((weak)) int replaceable(void) { return 1; }
int replaceable_through_library(void) { return replaceable(); }
__attribute__((weak)) struct pair replaceable_pair(void) { return (struct pair){1, 1}; }
long replaceable_pair_through_library(void) { return replaceable_pair().b; }
void exit(int);
__attribute__((weak)) void may_return(void) { exit(9); }
int after_may_return(void) { may_return(); return 5; }
const char *file_static(void) { cursor[0] = 'A'; return buffer; }
