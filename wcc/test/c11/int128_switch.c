int printf(const char *, ...);

static int of_signed(__int128 x) {
  switch (x) {
  case -2: return 1;
  case 0: return 2;
  case 1 ... 9: return 3;
  case 0x7fffffffffffffff: return 4;
  default: return 5;
  }
}

static int of_unsigned(unsigned __int128 x) {
  int passed = 0;
  switch (x) {
  case 7: passed += 1;
  case 8: passed += 10; break;
  case 100: return 100;
  }
  return passed;
}

int main(void) {
  __int128 one = 1;
  printf("%d %d %d %d\n", of_signed(-2), of_signed(0), of_signed(5), of_signed(10));
  printf("%d %d %d\n", of_signed(0x7fffffffffffffff), of_signed(one << 64), of_signed((one << 64) - 2));
  printf("%d %d %d %d\n", of_unsigned(7), of_unsigned(8), of_unsigned(100), of_unsigned((one << 64) + 7));
  return 0;
}
