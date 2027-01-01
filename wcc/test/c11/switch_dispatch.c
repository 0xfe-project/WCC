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

#define STEP(n) case n: return (int)((n) & 127) * 3 + 1;
#define EIGHT(n)                                                                                   \
  STEP(n) STEP(n + 1) STEP(n + 2) STEP(n + 3) STEP(n + 4) STEP(n + 5) STEP(n + 6) STEP(n + 7)

#define TABLES(name, type)                                                                         \
  __attribute__((noinline)) static int name(type value) {                                          \
    switch (value) {                                                                               \
      EIGHT(-20) EIGHT(-12) EIGHT(-4)                                                              \
    case 1000 ... 2000: return 50;                                                                 \
      EIGHT(3000) EIGHT(3010) EIGHT(3020)                                                          \
    case 3008: case 3018: case 3028: case 3030: return 51;                                         \
    case 3019: break;                                                                              \
    case 90000: return 52;                                                                         \
      EIGHT(-2147483647 - 1) EIGHT(-2147483647 + 7) EIGHT(-2147483647 + 15)                        \
      EIGHT(2147483640) EIGHT(2147483632) EIGHT(2147483624)                                        \
    default: return -1;                                                                            \
    }                                                                                              \
    return 53;                                                                                     \
  }

TABLES(int_tables, int)
TABLES(unsigned_tables, unsigned)
TABLES(long_tables, long long)
TABLES(unsigned_long_tables, unsigned long long)
TABLES(int128_tables, __int128)
TABLES(unsigned_int128_tables, unsigned __int128)
TABLES(short_tables, short)

__attribute__((noinline)) static int wide_edges(unsigned long long value) {
  switch (value) {
    EIGHT(0xfffffffffffffff8ull) EIGHT(0xfffffffffffffff0ull) EIGHT(0xffffffffffffffe8ull)
    EIGHT(0x8000000000000000ull) EIGHT(0x7ffffffffffffff8ull) EIGHT(0x7ffffffffffffff0ull)
    EIGHT(0ull) EIGHT(8ull) EIGHT(0x100000000ull) EIGHT(0x100000008ull)
  }
  return -1;
}

__attribute__((noinline)) static int all_values(unsigned value) {
  switch (value) {
  case 0 ... 9: return 1;
  case 10 ... 4294967295u: return 2;
  }
  return 3;
}

__attribute__((noinline)) static int letters(int c) {
  switch (c) {
  case ' ': case '\t' ... '\r': return 1;
  case '0' ... '9': return 2;
  case 'a' ... 'z': case 'A' ... 'Z': case '_': return 3;
  case '+': case '-': case '*': case '/': return 4;
  case '(': case '[': case '{': return 5;
  case ')': case ']': case '}': return 6;
  case '<': case '>': case '=': case '!': return 7;
  case '"': case '\'': return 8;
  case 0: case -1: return 9;
  }
  return 0;
}

__attribute__((noinline)) static int leaves_array_scopes(int count, int value) {
  int sum = 0;
  for (int round = 0; round < count; round++) {
    int outer[count + 1];
    outer[round] = round;
    switch (value + round) {
      STEP(40)
    case 0: case 1: case 2: case 3: {
      int inner[round + 1];
      inner[round] = 7;
      if (round % 2) break;
      sum += inner[round];
    }
    case 4: case 5: case 6: case 7: sum += 1; break;
    case 8: case 9: case 10: case 11: {
      int inner[2 * round + 1];
      inner[2 * round] = 2;
      sum += inner[2 * round];
      if (round % 3) continue;
      break;
    }
    case 12: case 13: case 14: sum += 1000; break;
    case 15: case 16: case 17: continue;
    case 18: case 19: sum += 5;
    }
    sum += outer[round] * 100;
  }
  return sum;
}

static unsigned long long table_checks(void) {
  static const long long bases[] = {0, 1000, 2000, 3000, 90000, 2147483647ll, -2147483648ll,
                                    4294967296ll, 4294970296ll, -4294967296ll, 1ll << 62,
                                    9223372036854775807ll, -1ll << 63};
  unsigned long long hash = 0;
  for (int b = 0; b < sizeof bases / sizeof *bases; b++)
    for (int near = -50; near < 50; near++) {
      unsigned long long bits = (unsigned long long)bases[b] + near;
      long long v = bits;
      __int128 beyond = (__int128)v + ((__int128)1 << 64);
      int results[] = {int_tables(v), unsigned_tables(v), long_tables(v), unsigned_long_tables(v),
                       int128_tables(v), unsigned_int128_tables(v), int128_tables(beyond),
                       unsigned_int128_tables(beyond), short_tables(v), wide_edges(v),
                       all_values(v), letters(v)};
      for (int i = 0; i < sizeof results / sizeof *results; i++)
        hash = hash * 31 + results[i];
    }
  for (int value = -3; value < 24; value++)
    hash = hash * 31 + leaves_array_scopes(20, value);
  return hash;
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
  printf("\n%llu\n", table_checks());
  return 0;
}
