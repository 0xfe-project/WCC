#include <stdint.h>
#include <stdio.h>

struct Regs {
  int status;
  unsigned char flags;
  short delta;
};

static volatile int g_vol = 10;

static int read_vol_ptr(volatile int *p, int n) {
  int sum = 0;
  for (int i = 0; i < n; i++) {
    sum += *p;
  }
  return sum;
}

static int write_and_read_vol_ptr(volatile int *p) {
  *p = 11;
  *p = 22;
  int a = *p;
  *p += 5;
  int b = (*p)++;
  int c = ++(*p);
  return a + b + c + *p;
}

static int test_ptr_volatile(int *a, int *b) {
  int *volatile pv = a;
  int x = *pv;
  pv = b;
  int y = *pv;
  *pv = 99;
  return x + y + *pv;
}

static int test_volatile_locals(int seed) {
  volatile int vi = seed;
  volatile unsigned char vu8 = 200;
  volatile short vi16 = -12;
  volatile long long vi64 = 100000000000LL;
  volatile double vd = 1.5;

  vi += 4;
  int pre = ++vi;
  int post = vi++;
  vi -= 2;
  (void)vi;

  vu8 += 50;
  vi16 -= 30;
  vi64 += 7;
  vd += 2.25;

  return pre + post + vi + (int)vu8 + (int)vi16 + (int)(vi64 - 100000000000LL) + (int)(vd * 4.0);
}

static int test_volatile_struct(void) {
  volatile struct Regs r;
  r.status = 7;
  r.flags = 0x5a;
  r.delta = -3;
  r.status += 10;
  return r.status + (int)r.flags + (int)r.delta;
}

static int test_volatile_array(void) {
  volatile int arr[4];
  arr[0] = 1;
  arr[1] = 2;
  arr[2] = 3;
  arr[3] = 4;
  int s = 0;
  for (int i = 0; i < 4; i++)
    s += arr[i];
  return s;
}

int main(void) {
  int a = 3, b = 8;
  printf("g=%d\n", read_vol_ptr(&g_vol, 4));
  int rw = write_and_read_vol_ptr(&g_vol);
  printf("rw=%d g=%d\n", rw, (int)g_vol);
  int pv = test_ptr_volatile(&a, &b);
  printf("pv=%d b=%d\n", pv, b);
  printf("loc=%d\n", test_volatile_locals(5));
  printf("st=%d\n", test_volatile_struct());
  printf("arr=%d\n", test_volatile_array());
  return 0;
}
