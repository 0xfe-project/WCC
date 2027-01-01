int printf(const char *, ...);

#define CLASSIFY(name, type)                                                                       \
  __attribute__((noinline)) static int name(type value) {                                          \
    switch (value) {                                                                               \
    case 1: return 1;                                                                              \
    case 2: case 3: case 4: return 2;                                                              \
    case 10 ... 20: return 3;                                                                      \
    case 21: return 3;                                                                             \
    case 22: case 23: return 4;                                                                    \
    case -5: return 5;                                                                             \
    case -6: return 6;                                                                             \
    case 1000: return 7;                                                                           \
    case 2147483647: return 8;                                                                     \
    case -2147483647 - 1: return 9;                                                                \
    case 100: case 101: break;                                                                     \
    default: return -1;                                                                            \
    case 30: return 10;                                                                            \
    }                                                                                              \
    return 11;                                                                                     \
  }

CLASSIFY(of_int, int)
CLASSIFY(of_unsigned, unsigned)
CLASSIFY(of_long, long long)
CLASSIFY(of_unsigned_long, unsigned long long)
CLASSIFY(of_schar, signed char)
CLASSIFY(of_ushort, unsigned short)

__attribute__((noinline)) static int extremes(unsigned long long value) {
  switch (value) {
  case 0: return 1;
  case 0xffffffffffffffffull: return 2;
  case 0x8000000000000000ull: return 3;
  case 0x7fffffffffffffffull: return 4;
  case 0xfffffffffffffff0ull ... 0xfffffffffffffffeull: return 5;
  case 5: case 6: case 7: return 6;
  case 9: return 7;
  case 11: return 8;
  }
  return 0;
}

__attribute__((noinline)) static int falls_through(int value) {
  int sum = 0;
  switch (value) {
  case 1: sum += 1;
  case 2: sum += 2;
  case 3: case 4: sum += 4; break;
  case 9: { default: sum += 100; }
  case 6: sum += 8;
  case 7: if (sum) { case 8: sum += 16; } break;
  case 12: sum = 5;
  }
  return sum;
}

int main(void) {
  long long values[] = {0, 1, 4, 5, 9, 10, 20, 21, 23, 24, -5, -6, -7, 1000, 2147483647ll,
                        -2147483648ll, 2147483648ll, 4294967291ll, 4294967290ll, 100, 101, 102,
                        30, -1, 65531, 4294967297ll};
  for (int i = 0; i < sizeof values / sizeof *values; i++) {
    long long v = values[i];
    printf("%lld: %d %d %d %d %d %d\n", v, of_int(v), of_unsigned(v), of_long(v),
           of_unsigned_long(v), of_schar(v), of_ushort(v));
  }
  unsigned long long hash = 0;
  for (long long v = -300; v < 1200; v++)
    hash = hash * 31 + of_int(v) + of_unsigned(v) * 3 + of_long(v) * 5 + of_unsigned_long(v) * 7 +
           of_schar(v) * 11 + of_ushort(v) * 13 + falls_through(v) * 17;
  printf("%llu\n", hash);

  unsigned long long edges[] = {0, 1, 5, 6, 7, 8, 9, 11, -1, -2, -16, -17, 0x7fffffffffffffffull,
                                0x8000000000000000ull, 0x8000000000000001ull};
  for (int i = 0; i < sizeof edges / sizeof *edges; i++)
    printf("%d ", extremes(edges[i]));
  printf("\n");
  return 0;
}
