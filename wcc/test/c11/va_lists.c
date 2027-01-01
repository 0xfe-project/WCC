#include <stdarg.h>

int vprintf(const char *, va_list);
int vsnprintf(char *, unsigned long, const char *, va_list);
int printf(const char *, ...);

static int print(const char *format, ...) {
  va_list ap;
  va_start(ap, format);
  int length = vprintf(format, ap);
  va_end(ap);
  return length;
}

static int print_twice(const char *format, ...) {
  char text[64];
  va_list ap, again;
  va_start(ap, format);
  va_copy(again, ap);
  int length = vsnprintf(text, sizeof text, format, ap);
  va_end(ap);
  length += vprintf(format, again);
  va_end(again);
  printf("%s", text);
  return length;
}

static int next_int(va_list *ap) {
  return va_arg(*ap, int);
}

static int through_ellipsis(int n, ...) {
  va_list ap;
  va_start(ap, n);
  int value = next_int(va_arg(ap, va_list *));
  va_end(ap);
  return value;
}

static int forwarded(int n, ...) {
  va_list ap;
  va_start(ap, n);
  int first = through_ellipsis(1, &ap);
  int second = next_int(&ap);
  double third = va_arg(ap, double);
  va_end(ap);
  return first * 100 + second * 10 + (int)third;
}

int main(void) {
  int length = print("%d %s %g %c %lld\n", 3, "abc", 2.5, 'x', 1LL << 40);
  printf("%d\n", length);
  printf("%d\n", print_twice("%g %d %d %d %d %d %d %d\n", 0.5, 1, 2, 3, 4, 5, 6, 7));
  printf("%d\n", forwarded(3, 1, 2, 3.5));
  return 0;
}
