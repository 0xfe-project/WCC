int printf(const char *, ...);
void exit(int);

__attribute__((noreturn)) static void leave(int code);
__attribute__((noinline, cold)) static int slow(int x) { return x * 3; }
static inline __attribute__((always_inline)) int quick(int x) { return x + 1; }
static int unused_here(void) __attribute__((unused));
static int unused_here(void) { return 0; }
__attribute__((weak)) int replaceable(void) { return 7; }
__attribute__((__noinline__)) int outer(void) { return replaceable(); }
struct __attribute__((packed)) tight { char c; int i; };
struct wide { char c; } __attribute__((aligned(32)));
static __attribute__((aligned(64))) char page[3];
static int still_compiles = 4;

static int fall(int x) {
  int total = 0;
  switch (x) {
  case 1:
    total += 1;
    __attribute__((fallthrough));
  case 2:
    total += 10;
    __attribute__((__fallthrough__));
  default:
    total += 100;
  }
  return total;
}

static long long hidden(long long x) {
  __asm__ volatile("" : "+r"(x) : : "memory");
  return x;
}

static int kept(int *p) {
  int before = *p;
  __asm__ __volatile__("" : : "r"(p) : "memory");
  asm volatile("" ::: "memory");
  double half = 0.5;
  __asm__("" : "+r"(half));
  return before + *p + (half == 0.5);
}

static inline int never_called(void) {
  int x;
  __asm__("mov %0, #1" : "=r"(x));
  return x;
}

static int classify(int x) {
#pragma STDC FP_CONTRACT OFF
  if (__builtin_expect(!!(x > 3), 1))
    return 1;
  if (x == 3)
    return 2;
  if (x < 3)
    return 3;
  __builtin_unreachable();
}

static void leave(int code) { exit(code); }

int main(void) {
  int five = 5;
  printf("%d %d %d %d\n", slow(2), quick(2), outer(), still_compiles);
  printf("%d %d %d\n", (int)sizeof(struct tight), (int)sizeof(struct wide), (int)((unsigned long)page % 64));
  printf("%d %d %d\n", fall(1), fall(2), fall(3));
  printf("%lld %d\n", hidden(1ll << 40), kept(&five));
  printf("%d %d %d\n", classify(4), classify(3), classify(2));
  leave(3);
}
