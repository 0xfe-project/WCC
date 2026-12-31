int printf(const char *, ...);

typedef struct { long f[4]; } Four;

__attribute__((noinline)) static void fill(long *p, int n, long from) {
  for (int i = 0; i < n; i++) p[i] = from + i;
}

__attribute__((noinline)) static Four four(long from) {
  Four x;
  fill(x.f, 4, from);
  return x;
}

static inline long summed(long from) {
  long a[16];
  fill(a, 16, from);
  return a[0] + a[15];
}

#define BLOCK(k) case k: { long a[16]; fill(a, 16, n + k); total += a[3] + deep(n - 1); break; }
#define VALUE(k) ({ long a[16]; Four x = four(n + k); fill(a, 16, k); x.f[1] + a[2]; })

static long deep(long n) {
  long total = 0;
  if (n == 0) return 0;
  switch (n % 16) {
    BLOCK(0) BLOCK(1) BLOCK(2) BLOCK(3) BLOCK(4) BLOCK(5) BLOCK(6) BLOCK(7)
    BLOCK(8) BLOCK(9) BLOCK(10) BLOCK(11) BLOCK(12) BLOCK(13) BLOCK(14) BLOCK(15)
  }
  return total;
}

static long values(long n) {
  if (n == 0) return 0;
  long total = VALUE(0) + VALUE(1) + VALUE(2) + VALUE(3) + VALUE(4) + VALUE(5) + VALUE(6) + VALUE(7) +
               VALUE(8) + VALUE(9) + VALUE(10) + VALUE(11) + VALUE(12) + VALUE(13) + VALUE(14) + VALUE(15);
  return total + values(n - 1);
}

__attribute__((noinline)) static long difference(Four a, Four b) { return a.f[0] * 1000 + b.f[3] - a.f[3] * 10; }

int main(void) {
  printf("%ld %ld\n", deep(3000), values(3000));
  long n = 5;
  printf("%ld\n", difference(({ Four a = four(n); a; }), ({ Four b = four(n + 7); b; })));
  printf("%ld\n", ({ Four a = four(1); a; }).f[2] + ({ Four b = four(20); b; }).f[2]);
  printf("%ld\n", ({ long a[4]; fill(a, 4, 3); a[1]; }) * ({ long b[4]; fill(b, 4, 30); b[1]; }));
  long s = 0;
  { long a[4]; fill(a, 4, 1); s += a[0]; { long b[4]; fill(b, 4, 10); s += a[3] * b[3]; } { long c[4]; fill(c, 4, 20); s += a[2] * c[1]; } s += a[1]; }
  printf("%ld %ld\n", s, summed(1) + summed(2) + summed(3));
  return 0;
}
