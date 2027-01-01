int printf(const char *, ...);
typedef unsigned long long u64;
typedef long long i64;
static u64 digest = 14695981039346656037ull;
static void mix(u64 x) { digest = (digest ^ x) * 1099511628211ull; digest ^= digest >> 29; }

static const u64 values[] = {0, 1, 2, 3, 127, 128, 255, 256, 32767, 32768, 65535, 65536,
  0x7fffffff, 0x80000000, 0xffffffff, 0x100000000, 0x7fffffffffffffff, 0x8000000000000000,
  0x8000000000000001, 0xffffffffffffffff, 0xfffffffffffffffe, 0xffffffff80000000, 0xb504f333, 3037000500};
#define COUNT (int)(sizeof(values) / sizeof(*values))

#define CHECK(A, B, R) do {                                            \
    for (int i = 0; i < COUNT; i++)                                    \
      for (int j = 0; j < COUNT; j++) {                                \
        A a = (A)values[i]; B b = (B)values[j]; R r = 0;               \
        mix(__builtin_add_overflow(a, b, &r)); mix((u64)r);            \
        mix(__builtin_sub_overflow(a, b, &r)); mix((u64)r);            \
        mix(__builtin_mul_overflow(a, b, &r)); mix((u64)r);            \
      }                                                                \
    printf(#A " " #B " " #R " %llx\n", digest);                        \
  } while (0)

static int named_forms(void) {
  int s; long l; long long ll; unsigned u; unsigned long ul; unsigned long long ull;
  int bits = __builtin_sadd_overflow(2147483647, 1, &s) | __builtin_saddl_overflow(1, 2, &l) << 1 |
             __builtin_saddll_overflow(1ll << 62, 1ll << 62, &ll) << 2 | __builtin_uadd_overflow(~0u, 1, &u) << 3 |
             __builtin_usubl_overflow(1, 2, &ul) << 4 | __builtin_umulll_overflow(1ull << 32, 1ull << 32, &ull) << 5;
  mix(s); mix(l); mix(ll); mix(u); mix(ul); mix(ull);
  return bits;
}

int main(void) {
  CHECK(i64, i64, i64);
  CHECK(u64, u64, u64);
  CHECK(int, int, int);
  CHECK(unsigned, unsigned, unsigned);
  CHECK(int, int, i64);
  CHECK(i64, int, i64);
  CHECK(u64, unsigned, u64);
  CHECK(i64, i64, int);
  CHECK(u64, u64, unsigned);
  CHECK(i64, i64, u64);
  CHECK(u64, u64, i64);
  CHECK(u64, i64, i64);
  CHECK(int, u64, u64);
  CHECK(i64, u64, int);
  CHECK(short, unsigned char, signed char);
  CHECK(signed char, signed char, signed char);
  CHECK(unsigned short, unsigned short, unsigned short);
  CHECK(long, long, long);
  CHECK(unsigned long, unsigned long, unsigned long);
  int bits = named_forms();
  printf("%d %llx\n", bits, digest);
  return 0;
}
