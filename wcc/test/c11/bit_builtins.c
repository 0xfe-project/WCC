int printf(const char *, ...);

static volatile unsigned int narrow[] = {1, 2, 0x80, 0x8000, 0x12345678, 0x80000000u, 0xffffffffu};
static volatile unsigned long long wide[] = {
    1, 2, 0x80, 0x12345678, 0x80000000u, 0x100000000ull, 0x123456789abcdef0ull,
    0x8000000000000000ull, 0xffffffffffffffffull};

int main(void) {
  printf("%d %d %d\n", __builtin_clzll(1), __builtin_ctzll(1), __builtin_popcountll(1));
  printf("%d %d %d\n", __builtin_clzl(1), __builtin_ctzl(1), __builtin_popcountl(1));
  printf("%d %d %d\n", __builtin_clzll(-1), __builtin_ctzll(-1), __builtin_popcountll(-1));
  printf("%d %d\n", __builtin_popcount(0), __builtin_popcountll(0));
  signed char byte = -3;
  printf("%d %d\n", __builtin_popcount(byte), __builtin_popcountll(byte));
  for (int i = 0; i < 7; i++) {
    unsigned x = narrow[i];
    printf("%d %d %d ", __builtin_clz(x), __builtin_ctz(x), __builtin_popcount(x));
    printf("%d %d %d ", __builtin_clzll(x), __builtin_ctzl(x), __builtin_popcountll(x));
    printf("%x %x %llx\n", __builtin_bswap16(x), __builtin_bswap32(x),
           (unsigned long long)__builtin_bswap64(x));
  }
  for (int i = 0; i < 9; i++) {
    unsigned long long x = wide[i];
    printf("%d %d %d ", __builtin_clzl(x), __builtin_ctzll(x), __builtin_popcountl(x));
    printf("%llx\n", (unsigned long long)__builtin_bswap64(x));
  }
  printf("%d\n", (int)sizeof(__builtin_expect((char)1, 1)));
  if (__builtin_expect(!!(wide[5]), 0))
    printf("high half counts\n");
  printf("%ld\n", __builtin_expect(wide[6], 1));
  return 63 - __builtin_clzll(wide[4]);
}
