int printf(const char *, ...);

struct index { int i; };

static int with_struct(struct index at) {
  volatile char large[60000];
  large[at.i] = 1;
  return large[at.i];
}

static int with_integer(int at) {
  volatile char large[60000];
  large[at] = 2;
  return large[at];
}

int depth_by_struct(int n) {
  if (n == 0) {
    struct index first = {0};
    return with_struct(first);
  }
  return depth_by_struct(n - 1) + 1;
}

int depth_by_integer(int n) {
  return n == 0 ? with_integer(0) : depth_by_integer(n - 1) + 1;
}

int main(void) {
  printf("%d %d\n", depth_by_struct(1000), depth_by_integer(1000));
  return 0;
}
