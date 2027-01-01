#include <stdarg.h>

typedef struct { _Alignas(32) int value; } Aligned;

static int last_after_aligned(int n, ...) {
  va_list ap;
  va_start(ap, n);
  int first = va_arg(ap, int);
  Aligned aligned = va_arg(ap, Aligned);
  int last = va_arg(ap, int);
  va_end(ap);
  return first == 7 && aligned.value == 77 ? last : -1;
}

int main(void) {
  Aligned aligned = {77};
  return last_after_aligned(1, 7, aligned, 42) == 42 ? 0 : 1;
}
