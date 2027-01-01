#include <stdarg.h>

typedef long double Real;
typedef struct { Real x; } One;
typedef struct { Real x, y; } Two;
typedef struct { Real x[4]; } Four;
typedef struct { Real x[5]; } Five;
typedef struct { Real x; int tag; } Tagged;
typedef struct { char lead; Real x; } Led;
typedef struct { double d; Real x; } Mixed;
typedef struct { One inner; } Nested;
typedef union { Real x; int i; } OrInt;
typedef union { Real x; double d[2]; } OrDoubles;
typedef union { Real x; long words[2]; } OrWords;
typedef union { long words[2]; Real x; } WordsOr;
typedef union { Real x; struct { long low; unsigned short high; } bits; } OrBits;
typedef struct { char name[3]; Tagged items[2]; Real *link; } Record;

typedef struct { double a, b; } Doubles;
typedef struct { float a, b, c; } Floats;
typedef struct { long l; double d; } LongAndDouble;
typedef struct { long l; int i; } Integers;
typedef struct { long l[3]; } Longs;

typedef Real (*Binary)(Real, Real);

#define EACH_AGGREGATE(X) \
  X(One) X(Two) X(Four) X(Five) X(Tagged) X(Led) X(Mixed) X(Nested) \
  X(OrInt) X(OrDoubles) X(OrWords) X(WordsOr) X(OrBits)

#define DECLARE(T) \
  T PASTE(SIDE, _return_##T)(T *from); \
  Real PASTE(SIDE, _take_##T)(int before, T value, Real after); \
  T PASTE(SIDE, _pass_##T)(T a, T b); \
  T PASTE(SIDE, _next_##T)(va_list *ap);

#define PASTE_(a, b) a##b
#define PASTE(a, b) PASTE_(a, b)

#define DECLARE_SIDE \
  EACH_AGGREGATE(DECLARE) \
  extern Real PASTE(SIDE, _global), PASTE(SIDE, _table)[9]; \
  extern Record PASTE(SIDE, _record); \
  extern _Thread_local Real PASTE(SIDE, _thread); \
  Real PASTE(SIDE, _many)(int a, Real b, double c, Real d, long e, Real f, float g, Real h, Real i, Real j, Real k, \
                          Real l, Real m, Real n, Real o, char p); \
  Real PASTE(SIDE, _after_ints)(int a, int b, int c, int d, int e, int f, int g, int h, int i, Real x, int j); \
  Real PASTE(SIDE, _apply)(Binary f, Real a, Real b); \
  Real PASTE(SIDE, _subtract)(Real a, Real b); \
  Binary PASTE(SIDE, _operation)(void); \
  void PASTE(SIDE, _scale)(void *reals, int count, Real by); \
  void PASTE(SIDE, _rescale)(Record *record); \
  Real PASTE(SIDE, _sum)(const char *kinds, va_list ap); \
  Real PASTE(SIDE, _jump)(Real a, Real b); \
  void PASTE(SIDE, _exercise)(void);

#define SIDE first
DECLARE_SIDE
#undef SIDE
#define SIDE second
DECLARE_SIDE
#undef SIDE
