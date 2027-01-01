#include <stddef.h>
#include "shared.h"

int printf(const char *, ...);
int vprintf(const char *, va_list);
int snprintf(char *, unsigned long, const char *, ...);
int sscanf(const char *, const char *, ...);
int vsscanf(const char *, const char *, va_list);
int memcmp(const void *, const void *, unsigned long);
void *memcpy(void *, const void *, unsigned long);
Real strtold(const char *, char **);
Real sqrtl(Real);
Real powl(Real, Real);
Real fabsl(Real);
Real frexpl(Real, int *);
Real modfl(Real, Real *);
long lrintl(Real);

#ifdef IS_FIRST
#define SIDE first
#define OTHER second
#else
#define SIDE second
#define OTHER first
#endif
#define MINE(name) PASTE(SIDE, name)
#define THEIRS(name) PASTE(OTHER, name)
#define SHOW(...) printf(__VA_ARGS__)

#ifdef __wcc__
#define MUSTTAIL __attribute__((musttail))
#else
#define MUSTTAIL
#endif

#ifdef __x86_64__
#define VALUE_BYTES 10
#else
#define VALUE_BYTES 16
#endif

Real MINE(_global) = -1234.5625L;
Real MINE(_table)[9] = {0.0L, -0.0L, 1, 0x1p-1074L, -0x1.8p-1030L, 0x1.fffffffffffffp1023L, __builtin_inf(), 0x1.123456789abcdp-3L, 0x1p-1022L};
Record MINE(_record) = {"ab", {{1.5L, 7}, {-2.25L, 9}}, &MINE(_global)};
_Thread_local Real MINE(_thread) = 6.5L;

#define DEFINE(T) \
  T MINE(_return_##T)(T *from) { return *from; } \
  Real MINE(_take_##T)(int before, T value, Real after) { return before * after + value.FIRST_##T; } \
  T MINE(_pass_##T)(T a, T b) { b.FIRST_##T -= a.FIRST_##T; return b; } \
  T MINE(_next_##T)(va_list *ap) { return va_arg(*ap, T); }

#define FIRST_One x
#define FIRST_Two y
#define FIRST_Four x[3]
#define FIRST_Five x[4]
#define FIRST_Tagged x
#define FIRST_Led x
#define FIRST_Mixed x
#define FIRST_Nested inner.x
#define FIRST_OrInt x
#define FIRST_OrDoubles x
#define FIRST_OrWords x
#define FIRST_WordsOr x
#define FIRST_OrBits x
EACH_AGGREGATE(DEFINE)

Real MINE(_many)(int a, Real b, double c, Real d, long e, Real f, float g, Real h, Real i, Real j, Real k,
                 Real l, Real m, Real n, Real o, char p) {
  SHOW("%d %Lg %g %Lg %ld %Lg %g %Lg %Lg %Lg %Lg %Lg %Lg %Lg %Lg %d\n", a, b, c, d, e, f, (double)g, h, i, j, k, l, m, n, o, p);
  Real *spilled = &n;
  return a + b * 2 + c - d + e * f - g + h * i - j + k - l * m + *spilled - o + p;
}

Real MINE(_after_ints)(int a, int b, int c, int d, int e, int f, int g, int h, int i, Real x, int j) {
  return a + b + c + d + e + f + g + h + i * x + j;
}

Real MINE(_apply)(Binary f, Real a, Real b) { return f(a, b) + 1; }
Real MINE(_subtract)(Real a, Real b) { return a - b; }
static Real multiply(Real a, Real b) { return a * b; }
Binary MINE(_operation)(void) { return multiply; }
Real MINE(_jump)(Real a, Real b) {
  MUSTTAIL
  return THEIRS(_subtract)(b, a);
}

void MINE(_scale)(void *reals, int count, Real by) {
  Real *values = reals;
  while (count--)
    *values++ *= by;
}

void MINE(_rescale)(Record *record) {
  for (int i = 0; i < 2; i++)
    record->items[i].x = record->items[i].x * 2 + record->items[i].tag++;
  *record->link += 0.5L;
}

Real MINE(_sum)(const char *kinds, va_list ap) {
  Real total = 0;
  for (; *kinds; kinds++)
    switch (*kinds) {
    case 'i': total += va_arg(ap, int); break;
    case 'l': total += va_arg(ap, long); break;
    case 'd': total += va_arg(ap, double); break;
    case 'L': total += va_arg(ap, Real); break;
    case 'D': total = total * 2 + va_arg(ap, Doubles).b; break;
    case 'F': total = total * 2 + va_arg(ap, Floats).c; break;
    case 'M': { LongAndDouble m = va_arg(ap, LongAndDouble); total = total * 2 + m.l - m.d; break; }
    case 'I': { Integers m = va_arg(ap, Integers); total = total * 2 + m.l - m.i; break; }
    case 'B': total = total * 2 + va_arg(ap, Longs).l[2]; break;
    case 'p': total += *va_arg(ap, Real *); break;
    }
  return total;
}

static Real sum(const char *kinds, ...) {
  va_list ap;
  va_start(ap, kinds);
  Real total = THEIRS(_sum)(kinds, ap);
  va_end(ap);
  return total;
}

static void show(const char *format, ...) {
  va_list ap;
  va_start(ap, format);
  vprintf(format, ap);
  va_end(ap);
}

static int scan(const char *text, const char *format, ...) {
  va_list ap;
  va_start(ap, format);
  int count = vsscanf(text, format, ap);
  va_end(ap);
  return count;
}

#define FORWARD(T) \
  static Real forward_##T(int count, ...) { \
    va_list ap; \
    va_start(ap, count); \
    Real total = 0; \
    while (count--) { \
      total = total * 2 + va_arg(ap, int); \
      total += THEIRS(_next_##T)(&ap).FIRST_##T; \
      total += va_arg(ap, Real); \
    } \
    va_end(ap); \
    return total; \
  }
EACH_AGGREGATE(FORWARD)

#define EXCHANGE(T) { \
    T a = {0}, b = {0}; \
    a.FIRST_##T = 3.25L; \
    b.FIRST_##T = -10.5L; \
    T c = THEIRS(_pass_##T)(a, b), d = THEIRS(_return_##T)(&c); \
    T (*through)(T, T) = THEIRS(_pass_##T); \
    T e = through(d, a); \
    SHOW(#T " %d %d %Lg %Lg %Lg %Lg %Lg\n", (int)sizeof(T), (int)_Alignof(T), c.FIRST_##T, d.FIRST_##T, e.FIRST_##T, \
         THEIRS(_take_##T)(3, a, 1.5L), forward_##T(5, 1, a, 0.5L, 2, b, 0.25L, 3, c, 1.0L, 4, a, 2.0L, 5, b, 4.0L)); \
  }

static Real falls_off(int which) { if (which) return 2; }

void MINE(_exercise)(void) {
  SHOW("sizes %d %d %d %d\n", (int)sizeof(Real), (int)_Alignof(Real), (int)sizeof(Record), (int)offsetof(Record, items));
  for (int i = 0; i < 9; i++)
    SHOW("%La %d\n", THEIRS(_table)[i], memcmp(&MINE(_table)[i], &THEIRS(_table)[i], VALUE_BYTES));
  volatile double exact[] = {0.0, -0.0, 1, 0x1p-1074, -0x1.8p-1030, 0x1.fffffffffffffp1023, __builtin_inf(), 0x1.123456789abcdp-3, 0x1p-1022};
  for (int i = 0; i < 9; i++) {
    Real stored = exact[i];
    SHOW("%d %d\n", memcmp(&stored, &THEIRS(_table)[i], VALUE_BYTES), (double)stored == exact[i]);
  }
  union { Real x; unsigned char bytes[16]; } nan = {(Real)(exact[6] - exact[6])};
  SHOW("nan %d %d %d\n", nan.x != nan.x, THEIRS(_subtract)(nan.x, 1) != 0, nan.bytes[VALUE_BYTES - 1] & 0x7f);

  SHOW("globals %Lg %Lg %Lg\n", THEIRS(_global), THEIRS(_thread), THEIRS(_record).items[1].x);
  THEIRS(_global) *= 2;
  THEIRS(_thread)++;
  Record copy = THEIRS(_record);
  Real linked = 4;
  copy.link = &linked;
  THEIRS(_rescale)(&copy);
  SHOW("record %Lg %d %Lg %d %Lg %s\n", copy.items[0].x, copy.items[0].tag, copy.items[1].x, copy.items[1].tag, linked, copy.name);

  Real reals[3] = {1, 2, 3}, lone = 0.75L;
  THEIRS(_scale)(reals, 3, 1.5L);
  THEIRS(_scale)(&lone, 1, 4);
  SHOW("pointers %Lg %Lg %Lg %Lg\n", reals[0], reals[1], reals[2], lone);

  SHOW("%Lg\n", THEIRS(_after_ints)(1, 2, 3, 4, 5, 6, 7, 8, 9, 2.5L, 100));
  SHOW("many %Lg\n", THEIRS(_many)(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16));
  SHOW("calls %Lg %Lg %Lg %Lg %Lg\n", THEIRS(_apply)(multiply, 3, 4), THEIRS(_operation)()(5, 6),
       MINE(_apply)(THEIRS(_subtract), THEIRS(_subtract)(9, 1), THEIRS(_subtract)(5, 2)), MINE(_jump)(2, 10), THEIRS(_jump)(3, 5));
  for (int i = 0; i < 20; i++) {
    THEIRS(_subtract)(i, 1);
    falls_off(0);
  }
  SHOW("discarded %Lg %Lg\n", THEIRS(_subtract)(3, 1), falls_off(1));

  SHOW("list %Lg\n", sum("LiLlpLLLLLLLLiiiiiiLd", 1.5L, 2, 3.5L, 4L, &lone, 5.0L, 6.0L, 7.0L, 8.0L, 9.0L, 10.0L, 11.0L, 12.0L,
                          13, 14, 15, 16, 17, 18, 0.5L, 0.25));
  Doubles doubles = {1.5, 2.5};
  Floats floats = {1, 2, 3.5f};
  LongAndDouble mixed = {9, 0.5};
  Integers integers = {20, 4};
  Longs longs = {{1, 2, 3}};
  SHOW("list after structs %Lg %Lg %Lg\n",
       sum("ddDLFLMLIBL", 1.0, 2.0, doubles, 3.5L, floats, 4.5L, mixed, 5.5L, integers, longs, 6.5L),
       sum("DDDDDLMMMMMMML", doubles, doubles, doubles, doubles, doubles, 3.5L, mixed, mixed, mixed, mixed, mixed, mixed, mixed, 0.25L),
       sum("iiIIIIBLdddddddddL", 1, 2, integers, integers, integers, integers, longs, 1.5L, 1., 2., 3., 4., 5., 6., 7., 8., 9., 2.5L));
  EACH_AGGREGATE(EXCHANGE)

  Real x = 0, y = 0;
  int count = sscanf("2.5 -7.25e10", "%Lf %Lg", &x, &y);
  show("scan %d %Lf %.3Le\n", count, x, y);
  count = scan("3.5 11 0.125", "%Lf %d %Lf", &x, &(int){0}, &y);
  show("vscan %d %Lf %Lf %d\n", count, x, y, 5);
  char *end, text[64];
  x = strtold("12.5rest", &end);
  snprintf(text, sizeof text, "%d %Lg %s %Lg", 1, x, end, x * 2);
  SHOW("strtold %s\n", text);
  int exponent;
  Real whole, part = modfl(-3.75L, &whole), fraction = frexpl(24, &exponent);
  SHOW("math %Lg %Lg %Lg %Lg %Lg %d %ld %Lg\n", sqrtl(2.25L), powl(2, 10), part, whole, fraction, exponent, lrintl(6.5L), fabsl(-x));
  SHOW("conversions %ld %d %g %Lg %Lg\n", (long)THEIRS(_subtract)(0, 5), (int)(char)x, (double)(float)x, (Real)-3, (Real)(1ull << 63));
}

#ifdef IS_FIRST
int main(void) {
  first_exercise();
  second_exercise();
  return 0;
}
#endif
