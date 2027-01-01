#include <stdarg.h>

int printf(const char *, ...);

typedef int (*Row)[3];
typedef int (*Function)(int);

static int twice(int n) {
  return n * 2;
}

static void show(int n, ...) {
  va_list ap;
  va_start(ap, n);
  const char *literal = va_arg(ap, const char *);
  int after_literal = va_arg(ap, int);
  int *numbers = va_arg(ap, int *);
  int after_numbers = va_arg(ap, int);
  Row rows = va_arg(ap, Row);
  Function function = va_arg(ap, Function);
  double after_function = va_arg(ap, double);
  va_end(ap);
  printf("%s %d %d %d %d %d %f\n", literal, after_literal, numbers[4], after_numbers, rows[1][2],
         function(21), after_function);
}

int main(void) {
  int numbers[5] = {1, 2, 3, 4, 5};
  int rows[2][3] = {{1, 2, 3}, {4, 5, 6}};
  show(1, "long narrow string", 7, numbers, 8, rows, twice, 1.5f);
  return 0;
}
