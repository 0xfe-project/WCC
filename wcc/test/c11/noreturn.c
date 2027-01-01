#include <stdio.h>
#include <stdlib.h>

__attribute__((noreturn)) static void stop_attr(int code) {
  printf("stop_attr %d\n", code);
  exit(0);
}

#include <stdnoreturn.h>

_Noreturn static void stop_c11(int code) {
  printf("stop_c11 %d\n", code);
  exit(0);
}

__attribute__((__noreturn__)) static void stop_dunder(int code) {
  printf("stop_dunder %d\n", code);
  exit(0);
}

static int pick(int k) {
  if (k == 1) {
    stop_c11(1);
    return 99;
  }
  if (k == 2) {
    stop_attr(2);
    return 88;
  }
  if (k == 3) {
    stop_dunder(3);
    return 77;
  }
  return k;
}

int main(void) {
  printf("pick0=%d\n", pick(0));
  pick(1);
  printf("UNREACHABLE\n");
  return 1;
}
