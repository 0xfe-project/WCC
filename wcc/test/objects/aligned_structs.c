#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct { _Alignas(32) long l[4]; } Longs32;
typedef struct __attribute__((aligned(32))) { long l[4]; } Attributed32;
typedef struct { _Alignas(64) int i; } Small64;
typedef union { _Alignas(128) char c[130]; long l; } Union128;
typedef struct { _Alignas(32) double d[4]; } Doubles32;
typedef struct __attribute__((aligned(32))) { double d[4]; } DoublesAttributed32;
typedef struct { _Alignas(32) double d; } Double32;
typedef struct { _Alignas(32) float f[8]; } Floats32;
typedef struct { _Alignas(16) float f[4]; } Floats16;
typedef struct { _Alignas(16) double d[2]; } Doubles16;
typedef struct { _Alignas(16) long a; long b; } Member16;
typedef struct __attribute__((aligned(16))) { long a, b; } Attributed16;
typedef struct { Attributed16 inner; } Nested16;
typedef struct { _Alignas(16) char c; } Char16;
typedef struct __attribute__((packed)) { _Alignas(16) long a; long b; } Packed16;
typedef struct { long a, b; } Plain;
typedef Plain Typedef16 __attribute__((aligned(16)));
typedef Plain Typedef32 __attribute__((aligned(32)));
typedef Longs32 Typedef64 __attribute__((aligned(64)));
typedef __int128 Wide;

#define SHAPES(X)                                                              \
  X(Longs32) X(Attributed32) X(Small64) X(Union128) X(Doubles32)               \
  X(DoublesAttributed32) X(Double32) X(Floats32) X(Floats16) X(Doubles16)      \
  X(Member16) X(Attributed16) X(Nested16) X(Char16) X(Packed16) X(Typedef16)   \
  X(Typedef32) X(Typedef64) X(Wide)

#define PASTE_(a, b) a##_##b
#define PASTE(a, b) PASTE_(a, b)
#define HERE(name) PASTE(SIDE, name)
#define THERE(name) PASTE(OTHER, name)

#define INTERFACE(side, T)                                                     \
  T side##_##T##_registers(int, T, int);                                       \
  T side##_##T##_stack(long, long, long, long, long, long, long, int, T, int, T, char); \
  T side##_##T##_odd_stack(long, long, long, long, long, long, long, long, long, T, int); \
  T side##_##T##_fp_stack(double, double, double, double, double, double, double, \
                          double, float, T, float, T);                         \
  int side##_##T##_calls(void);
#define BOTH_INTERFACES(T) INTERFACE(ours, T) INTERFACE(theirs, T) int T##_variadic(int, ...);
SHAPES(BOTH_INTERFACES)

#ifdef SIDE

static void fill(void *object, int size, int seed) {
  for (int i = 0; i < size; i++)
    ((unsigned char *)object)[i] = seed + i;
}

static int value_bytes(const char *shape, int size) {
  return !strcmp(shape, "Small64") ? 4 : !strcmp(shape, "Union128") ? 130
       : !strcmp(shape, "Char16") ? 1 : !strcmp(shape, "Double32") ? 8 : size;
}

static int holds(const void *object, int size, int seed) {
  for (int i = 0; i < size; i++)
    if (((const unsigned char *)object)[i] != (unsigned char)(seed + i))
      return 0;
  return 1;
}

static int misaligned(volatile uintptr_t address, int align) {
#ifdef CHECKS_ALIGNMENT
  return address % align != 0;
#else
  return 0;
#endif
}

#define HOLDS(T, object, seed) holds(object, value_bytes(#T, sizeof(T)), seed)
#define ARRIVED(T, object, seed) (HOLDS(T, object, seed) && !misaligned((uintptr_t)(object), _Alignof(T)))

#define DEFINITIONS(T)                                                         \
  static T T##_answer(int is_right, T t) {                                     \
    if (is_right)                                                              \
      fill(&t, sizeof(T), 99);                                                 \
    return t;                                                                  \
  }                                                                            \
  T HERE(T##_registers)(int a, T t, int b) {                                   \
    return T##_answer(a == 1 && ARRIVED(T, &t, 10) && b == 2, t);              \
  }                                                                            \
  T HERE(T##_stack)(long a, long b, long c, long d, long e, long f, long g,    \
                    int h, T t, int i, T u, char j) {                          \
    return T##_answer(a + b + c + d + e + f + g + h == 36 && ARRIVED(T, &t, 20) && \
                      i == 9 && ARRIVED(T, &u, 30) && j == 10, t);             \
  }                                                                            \
  T HERE(T##_odd_stack)(long a, long b, long c, long d, long e, long f, long g, \
                        long h, long i, T t, int j) {                          \
    return T##_answer(a + b + c + d + e + f + g + h + i == 45 && ARRIVED(T, &t, 40) && \
                      j == 10, t);                                             \
  }                                                                            \
  T HERE(T##_fp_stack)(double a, double b, double c, double d, double e,       \
                       double f, double g, double h, float i, T t, float j, T u) { \
    return T##_answer(a + b + c + d + e + f + g + h + i == 45 && ARRIVED(T, &t, 50) && \
                      j == 10 && ARRIVED(T, &u, 60), t);                       \
  }                                                                            \
  int HERE(T##_calls)(void) {                                                  \
    T t, u, r;                                                                 \
    fill(&t, sizeof(T), 10);                                                   \
    r = THERE(T##_registers)(1, t, 2);                                         \
    if (!HOLDS(T, &r, 99) || !HOLDS(T, &t, 10))                                \
      return 1;                                                                \
    fill(&t, sizeof(T), 20);                                                   \
    fill(&u, sizeof(T), 30);                                                   \
    r = THERE(T##_stack)(1, 2, 3, 4, 5, 6, 7, 8, t, 9, u, 10);                 \
    if (!HOLDS(T, &r, 99))                                                     \
      return 2;                                                                \
    fill(&t, sizeof(T), 40);                                                   \
    r = THERE(T##_odd_stack)(1, 2, 3, 4, 5, 6, 7, 8, 9, t, 10);                \
    if (!HOLDS(T, &r, 99))                                                     \
      return 3;                                                                \
    fill(&t, sizeof(T), 50);                                                   \
    fill(&u, sizeof(T), 60);                                                   \
    r = THERE(T##_fp_stack)(1, 2, 3, 4, 5, 6, 7, 8, 9, t, 10, u);              \
    if (!HOLDS(T, &r, 99))                                                     \
      return 4;                                                                \
    fill(&t, sizeof(T), 70);                                                   \
    fill(&u, sizeof(T), 80);                                                   \
    int variadic = T##_variadic(1, t, 2, 3.0, u, 4);                           \
    if (variadic)                                                              \
      return 4 + variadic;                                                     \
    T (*volatile indirect)(int, T, int) = THERE(T##_registers);                \
    fill(&t, sizeof(T), 10);                                                   \
    r = indirect(1, t, 2);                                                     \
    return HOLDS(T, &r, 99) ? 0 : 9;                                           \
  }
SHAPES(DEFINITIONS)

#ifdef DEFINES_VARIADIC
#ifdef __APPLE__
#define MISREAD_BY_HOST(shape)                                      \
  (!strcmp(shape, "Doubles32") || !strcmp(shape, "DoublesAttributed32") || !strcmp(shape, "Typedef32"))
#else
#define MISREAD_BY_HOST(shape) !strcmp(shape, "Packed16")
#endif

#define VARIADIC(T)                                                            \
  int T##_variadic(int first, ...) {                                           \
    if (MISREAD_BY_HOST(#T))                                                   \
      return 0;                                                                \
    va_list list;                                                              \
    va_start(list, first);                                                     \
    T t = va_arg(list, T);                                                     \
    int second = va_arg(list, int);                                            \
    double third = va_arg(list, double);                                       \
    T u = va_arg(list, T);                                                     \
    int fourth = va_arg(list, int);                                            \
    va_end(list);                                                              \
    return !HOLDS(T, &t, 70) ? 1 : second != 2 || third != 3 ? 2               \
         : !HOLDS(T, &u, 80) ? 3 : fourth != 4 ? 4 : 0;                        \
  }
SHAPES(VARIADIC)
#endif

#else

#define CHECK(T)                                                               \
  {                                                                            \
    int here = ours_##T##_calls(), there = theirs_##T##_calls();               \
    if (here || there) {                                                       \
      printf("%s: case %d calling the host, case %d called by it\n", #T, here, there); \
      failures++;                                                              \
    }                                                                          \
  }

int main(void) {
  int failures = 0;
  SHAPES(CHECK)
  return failures != 0;
}

#endif
