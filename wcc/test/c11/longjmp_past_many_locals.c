#include <setjmp.h>
#include <stdio.h>

static jmp_buf back;
static unsigned long seen;

__attribute__((noinline)) static void mix(unsigned long value) { seen = seen * 31 + value; }
__attribute__((noinline)) static void leave(int value) { longjmp(back, value); }

#define EACH_OF_FIVE(M, n) M(n##0) M(n##1) M(n##2) M(n##3) M(n##4)
#define EACH_OF_25(M, n) EACH_OF_FIVE(M, n##0) EACH_OF_FIVE(M, n##1) EACH_OF_FIVE(M, n##2) EACH_OF_FIVE(M, n##3) EACH_OF_FIVE(M, n##4)
#define EACH_OF_125(M) EACH_OF_25(M, 10) EACH_OF_25(M, 11) EACH_OF_25(M, 12) EACH_OF_25(M, 13) EACH_OF_25(M, 14)
#define DEFINE_KEPT(n) unsigned long kept##n = (p * n) ^ q;
#define DEFINE_TEMPORARY(n) unsigned long temporary##n = p * (n + 7) + q;
#define MIX_KEPT(n) mix(kept##n);
#define MIX_TEMPORARY(n) mix(temporary##n);

__attribute__((noinline)) static unsigned long one_kept(unsigned long p, unsigned long q) {
  seen = 7;
  unsigned long kept = (p * 3) ^ q;
  if (setjmp(back)) {
    mix(kept);
    return seen;
  }
  EACH_OF_125(DEFINE_TEMPORARY)
  EACH_OF_125(MIX_TEMPORARY)
  seen = 7;
  leave(3);
  return 0;
}

__attribute__((noinline)) static unsigned long many_kept(unsigned long p, unsigned long q) {
  seen = 7;
  EACH_OF_125(DEFINE_KEPT)
  if (setjmp(back)) {
    EACH_OF_125(MIX_KEPT)
    return seen;
  }
  EACH_OF_125(DEFINE_TEMPORARY)
  EACH_OF_125(MIX_TEMPORARY)
  seen = 7;
  leave(3);
  return 0;
}

int main(void) {
  printf("%lx %lx\n", one_kept(12345678901ul, 987654321ul), many_kept(12345678901ul, 987654321ul));
  return 0;
}
