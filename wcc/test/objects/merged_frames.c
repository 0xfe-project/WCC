__attribute__((noinline)) static void fill(volatile char *bytes, int size) {
  for (int i = 0; i < size; i++)
    bytes[i] = 1;
}

static int scratch(int n) {
  volatile char bytes[48];
  for (int i = 0; i < 48; i++)
    bytes[i] = n;
  return bytes[n & 15];
}

__attribute__((noinline)) static int over_aligned(int n) {
  _Alignas(128) volatile char bytes[128];
  fill(bytes, 128);
  return scratch(n) + bytes[n & 127];
}

__attribute__((noinline)) static int at_depth(int n) {
  volatile char padding[16];
  fill(padding, 16);
  long kept = n + padding[0];
  int result = n ? at_depth(n - 1) : 0;
  return (over_aligned(3) != 4) + (kept != n + 1) + result;
}

int main(void) { return at_depth(20); }
