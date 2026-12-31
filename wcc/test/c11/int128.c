int printf(const char *, ...);
typedef unsigned long long u64;
typedef long long i64;
typedef unsigned __int128 u128;
typedef __int128 i128;
static u64 digest = 14695981039346656037ull;
static void mix(u64 x) { digest = (digest ^ x) * 1099511628211ull; digest ^= digest >> 29; }
static void mix128(u128 x) { mix((u64)x); mix((u64)(x >> 64)); }

static const u64 words[] = {0, 1, 3, 10, 0xffffffff, 0x100000000, 0x7fffffffffffffff,
                            0x8000000000000000, 0xffffffffffffffff, 0x123456789abcdef};
#define COUNT (int)(sizeof(words) / sizeof(*words))
struct holder { char c; i128 wide; };
static u128 from_global = 77;

static i128 passed(i128 a, int b, u128 c) { return a * b - (i128)c; }

static void check(u128 a, u128 b, int count) {
  i128 s = (i128)a, t = (i128)b;
  mix128(a + b); mix128(a - b); mix128(a * b); mix128(a & b); mix128(a | b); mix128(a ^ b);
  mix128(~a); mix128(-a); mix128(a << count); mix128(a >> count); mix128((u128)(s >> count));
  mix(a < b); mix(a <= b); mix(a == b); mix(a != b); mix(s < t); mix(s >= t); mix(!a); mix(a ? 1 : 2);
  if (b) { mix128(a / b); mix128(a % b); }
  if (t && !(t == -1 && a == (u128)1 << 127)) { mix128((u128)(s / t)); mix128((u128)(s % t)); }
  mix128((u128)(i64)a); mix128((u128)(int)a); mix((unsigned)a); mix((unsigned char)a); mix((_Bool)a);
  mix128((u128)passed(s, count, b));
  struct holder h = {1, s};
  h.wide += count;
  h.wide++;
  mix128((u128)h.wide);
  a += b; a <<= 3; a ^= b; a -= 9;
  mix128(a);
}

int main(void) {
  for (int i = 0; i < COUNT; i++)
    for (int j = 0; j < COUNT; j++) {
      for (int k = 0; k < COUNT; k += 3)
        check((u128)words[i] << 64 | words[j], (u128)words[k] << 64 | words[(i + k) % COUNT], (i * 13 + j * 7 + k) % 128);
      check((u128)words[i] * words[j], words[j], (i * 37 + j) % 128);
      printf("%llx\n", digest);
    }
  printf("%d %llx %d\n", (int)sizeof(struct holder), (u64)(from_global * 3), (int)((double)((u128)1 << 70) == 0x1p70));
  i128 big = -((i128)1 << 100);
  printf("%g %g %d\n", (double)big, (double)(float)(u128)12345678901234ull, (int)((i128)-3.7));
  return 0;
}
