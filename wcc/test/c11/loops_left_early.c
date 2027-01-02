#include <stdarg.h>
#include <stdio.h>

static unsigned long long seen;

static void note(unsigned long long value) { seen = seen * 31 + value; }

__attribute__((noinline)) static int found_at(const int *a, int x) {
  int i;
  for (i = 0; i < 4; i++)
    if (a[i] == x)
      break;
  return i;
}

__attribute__((noinline)) static int ten_times_where(const int *a, int x) {
  int i;
  for (i = 0; i < 4; i++)
    if (a[i] == x)
      goto out;
  return -1;
out:
  return i * 10;
}

__attribute__((noinline)) static void around_a_loop_that_never_runs(int a) {
  int v = a, i, j, n = 0;
  for (i = 0; i < 5; i += 2)
    for (j = 9; j < 8; j += 2)
      if (++n > 12)
        break;
  if (j == 3)
    v++;
  note(v);
}

__attribute__((noinline)) static void left_on_the_first_trip(int a) {
  int v = -1, i, j, n = 0;
  for (i = 0; i < 3; i += 2) {
    for (j = 9; j < 8; j++) {
      if (++n > 12)
        break;
      for (int k = 0; k < 3; k++)
        v = v * 3 + a;
    }
    if (v || a < 200)
      break;
  }
  note(i);
  if (v > 1)
    v = 5;
  note(v);
}

__attribute__((noinline)) static int is_last(int i) { return i >= 5; }

static void body_starts_with_a_condition_on_the_counter(void) {
  int i;
  for (i = 0;; i++) {
    if (i < 3)
      printf("trip %d\n", i);
    if (is_last(i))
      break;
  }
  printf("left at %d\n", i);
}

static int sum_of(int n, ...) {
  va_list args;
  int sum = 0;
  va_start(args, n);
  for (int i = 0; i < n; i++)
    sum = sum * 3 + va_arg(args, int);
  va_end(args);
  return sum;
}

static inline __attribute__((always_inline)) int noted_unless_impossible(unsigned b) {
  unsigned char v = 4;
  switch (b & 3) {
  case 7:
    v ^= v;
  }
  note(v);
  return 1;
}

static void values_made_from_each_other_in_a_loop(void) {
  for (int i = 0; i < 12; i++)
    for (int j = 0; j < 12; j += 5) {
      int six = 6;
      switch (sum_of(3, six, i, j) & 7) {
      default:
        note(noted_unless_impossible(six));
      }
    }
}

int main(void) {
  int a[] = {5, 6, 7, 8};
  for (int x = 4; x < 10; x++)
    printf("%d %d\n", found_at(a, x), ten_times_where(a, x));
  around_a_loop_that_never_runs(7);
  printf("%llu\n", seen);
  left_on_the_first_trip(7);
  printf("%llu\n", seen);
  body_starts_with_a_condition_on_the_counter();
  values_made_from_each_other_in_a_loop();
  printf("%llu\n", seen);
}
