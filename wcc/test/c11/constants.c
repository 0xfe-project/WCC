int printf(const char *, ...);

static unsigned wrapped = ((unsigned)-1 + 2) / 2;
static int quotient = (-2147483647 - 1) / 2;
static unsigned short half = (unsigned short)70000;
static unsigned char low = (unsigned char)~0u >> 1;
static unsigned long long wide = ~0u + 1ull;
static long long negative = ~0;
static _Bool truth[] = {0.5, 256, 0, (_Bool)0.0, !0.5, 0.5 && 1, 0.25 || 0};
static int ordered[] = {0.5 < 0.7, 0.7 <= 0.5, 1.5 == 1.0, 1.5 != 1.25, -1 < 0u, -1ll < 0u};
static double rounded = (float)0.1;
static float single = 0.1f + 0.2f;
static double from_unsigned = 18446744073709551615ull;
static unsigned long long from_double = 1e19;
static int remainder_length[17 % 5];
static unsigned rotated = (0x80000001u << 1) | (0x80000001u >> 31);
static int chosen = 0.5 ? 11 : 22;
static long shifted = 1L << 40;

enum { TOP = 1u << 31, BYTE = (signed char)0x80 };

static int classify(unsigned long long x) {
  switch (x) {
  case 1: return 1;
  case 0x100000001ull: return 2;
  case -1: return 3;
  case 0x7fffffffffffffffull ... 0x8000000000000001ull: return 4;
  default: return 0;
  }
}

static int classify_byte(signed char c) {
  switch (c) {
  case -128: return 1;
  case 127: return 2;
  case -5 ... 5: return 3;
  }
  return 0;
}

int main(void) {
  printf("%u %d %d %d %llu %lld\n", wrapped, quotient, half, low, wide, negative);
  for (int i = 0; i < 7; i++)
    printf("%d ", truth[i]);
  for (int i = 0; i < 6; i++)
    printf("%d ", ordered[i]);
  printf("\n%.17g %.9g %.17g %llu\n", rounded, (double)single, from_unsigned, from_double);
  printf("%d %x %d %ld\n", (int)sizeof(remainder_length), rotated, chosen, shifted);
  printf("%d %d\n", (int)TOP, BYTE);
  printf("%d %d %d %d %d %d\n", classify(1), classify(0x100000001ull), classify(-1ull),
         classify(1ull << 63), classify(0x7ffffffffffffffeull), classify(0x100000002ull));
  printf("%d %d %d %d\n", classify_byte(-128), classify_byte(127), classify_byte(-4), classify_byte(9));

  unsigned char byte = 200;
  signed char small = -1;
  _Bool flag = 1;
  unsigned short word = 0xffff;
  printf("%ld %ld %ld\n", (long)~byte, (long)(byte << 24), (long)(small << 4));
  printf("%d %d %d\n", (int)sizeof(byte << 1), (int)sizeof(~byte), (int)sizeof(-flag));
  printf("%d %d %ld\n", ~flag, ~byte < 0, (long)(word << 16));
  printf("%d %d %d\n", (int)sizeof(+byte), small >> 1, (int)sizeof(!byte));
  return 0;
}
