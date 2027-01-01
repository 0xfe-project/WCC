#include <stdarg.h>

typedef struct { double a, b; } Doubles;
typedef struct { float a, b, c; } Floats;
typedef struct { long l; double d; } LongAndDouble;
typedef struct { long l; int i; } Integers;

double sum(const char *kinds, va_list ap);

#ifdef CALLER
int printf(const char *, ...);

static double forward(const char *kinds, ...) {
  va_list ap;
  va_start(ap, kinds);
  double total = sum(kinds, ap);
  va_end(ap);
  return total;
}

int main(void) {
  Doubles doubles = {1.5, 2.5};
  Floats floats = {1, 2, 3.5f};
  LongAndDouble mixed = {9, 0.5};
  Integers integers = {20, 4};
  printf("%g %g %g %g\n", forward("diddidd", 1.0, 2, 3.0, 4.0, 5, 6.0, 7.0),
         forward("iiiiiiiiddddddddddid", 1, 2, 3, 4, 5, 6, 7, 8, 1., 2., 3., 4., 5., 6., 7., 8., 9., 10., 11, 12.),
         forward("DFMIdi", doubles, floats, mixed, integers, 1.0, 2),
         forward("DDDDDMMMMMMMIIFFFdi", doubles, doubles, doubles, doubles, doubles, mixed, mixed, mixed, mixed, mixed,
                 mixed, mixed, integers, integers, floats, floats, floats, 1.0, 2));
  return 0;
}
#else
double sum(const char *kinds, va_list ap) {
  double total = 0;
  for (; *kinds; kinds++) {
    total *= 2;
    switch (*kinds) {
    case 'i': total += va_arg(ap, int); break;
    case 'd': total += va_arg(ap, double); break;
    case 'D': { Doubles s = va_arg(ap, Doubles); total += s.b - s.a; break; }
    case 'F': { Floats s = va_arg(ap, Floats); total += s.c * s.b - s.a; break; }
    case 'M': { LongAndDouble s = va_arg(ap, LongAndDouble); total += s.l - s.d; break; }
    case 'I': { Integers s = va_arg(ap, Integers); total += s.l - s.i; break; }
    }
  }
  return total;
}
#endif
