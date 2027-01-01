#include <stdarg.h>

int printf(const char *, ...);
int vprintf(const char *, va_list);

typedef struct { int a, b, c; } Small;
typedef struct { char c; } Byte;
typedef struct { double x[4]; } Large;
typedef union { float f; char bytes[9]; } Mixed;
typedef struct { _Alignas(16) int value; } Aligned;

static void show(int n, ...) {
  va_list ap;
  va_start(ap, n);
  printf("%d\n", va_arg(ap, int));
  __int128 wide = va_arg(ap, __int128);
  printf("%llx %llx\n", (unsigned long long)(wide >> 64), (unsigned long long)wide);
  Byte byte = va_arg(ap, Byte);
  Small small = va_arg(ap, Small);
  printf("%c %d %d %d\n", byte.c, small.a, small.b, small.c);
  Large large = va_arg(ap, Large);
  printf("%f %f\n", large.x[0], large.x[3]);
  Mixed mixed = va_arg(ap, Mixed);
  printf("%c\n", mixed.bytes[8]);
  Aligned aligned = va_arg(ap, Aligned);
  printf("%d\n", aligned.value);
  const char *text = va_arg(ap, char *);
  printf("%s %d\n", text, va_arg(ap, int));
  va_end(ap);
}

static Small make(int a) {
  return (Small){a, a + 1, a + 2};
}

int main(void) {
  volatile int n = 8;
  char name[n];
  for (int i = 0; i < n - 1; i++)
    name[i] = (char)('a' + i);
  name[n - 1] = 0;
  printf("%s\n", name);

  Byte byte = {'x'};
  Large large = {{1, 2, 3, 4}};
  Mixed mixed = {.bytes = "12345678z"};
  Aligned aligned = {77};
  show(1, 7, (__int128)5 << 70, byte, make(3), large, mixed, aligned, name, 42);
  return 0;
}
