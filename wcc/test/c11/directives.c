int printf(const char *, ...);

#if 2147483647 + 1 > 0 && (1 << 31) > 0 && 0xffffffff + 1 == 0x100000000 && ~0u == 0xffffffffffffffff
enum { INTMAX_ARITHMETIC = 1 };
#else
enum { INTMAX_ARITHMETIC = 0 };
#endif

#define HAS_FEATURE defined(FEATURE)
#define FEATURE
#if HAS_FEATURE && defined FEATURE && !defined(MISSING)
enum { DEFINED_FROM_MACRO = 1 };
#else
enum { DEFINED_FROM_MACRO = 0 };
#endif

#define QUIETLY(x) _Pragma("GCC diagnostic push") x _Pragma("GCC diagnostic pop")
_Pragma("pack(push, 1)")
struct Packed {
  char a;
  int b;
};
_Pragma("pack(pop)")
QUIETLY(static int quiet = 3;)

#if 0
don't read this, it isn't "code
#endif

#include "directives.inc"
#define SECOND_TIME
#include "directives.inc"

int before_line = __LINE__;
#line 100 "renamed.c"
int at_line = __LINE__;
# 7 "again.c"
int at_marker = __LINE__;

int main(void) {
#warning this isn't an error
  printf("%d %d\n", INTMAX_ARITHMETIC, DEFINED_FROM_MACRO);
  printf("%d %d %d\n", (int)sizeof(struct Packed), quiet, only_second_time);
  printf("%d %d %d %s\n", before_line, at_line, at_marker, __FILE__);
  return 0;
}
