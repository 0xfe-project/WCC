#include <alloca.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int sum_alloca(int n) {
  int *buf = (int *)alloca((size_t)n * sizeof(int));
  for (int i = 0; i < n; i++)
    buf[i] = i + 1;
  int s = 0;
  for (int i = 0; i < n; i++)
    s += buf[i];
  return s;
}

static int sum_vla(int n) {
  int arr[n];
  for (int i = 0; i < n; i++)
    arr[i] = i * 2;
  int s = 0;
  for (int i = 0; i < n; i++)
    s += arr[i];
  return s;
}

static int multi_alloca_and_call(int n, int m) {
  int *a = (int *)alloca((size_t)n * sizeof(int));
  int *b = (int *)alloca((size_t)m * sizeof(int));
  for (int i = 0; i < n; i++) a[i] = i;
  for (int i = 0; i < m; i++) b[i] = i * 3;
  int s = sum_vla(16);
  for (int i = 0; i < n; i++) s += a[i];
  for (int i = 0; i < m; i++) s += b[i];
  return s;
}

static int large_vla(int n) {
  unsigned char buf[n];
  for (int i = 0; i < n; i++)
    buf[i] = (unsigned char)(i & 0xff);
  int s = 0;
  for (int i = 0; i < n; i++)
    s += buf[i];
  return s;
}

int main(void) {
  if (sum_alloca(10) != 55) return 1;
  if (sum_alloca(100) != 5050) return 2;
  if (sum_vla(10) != 90) return 3;
  if (sum_vla(64) != 4032) return 4;
  // sum_vla(16)=240, sum(0..9)=45, sum(0..4)*3=30 => 315
  if (multi_alloca_and_call(10, 5) != 315) return 5;
  // 8192 bytes (> 4 KiB): 32 * (0..255 sum = 32640) = 1044480
  if (large_vla(8192) != 1044480) return 6;
  return 0;
}
