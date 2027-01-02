#include <stdio.h>

typedef struct {
  long a, b, c;
} triple;

__attribute__((noinline)) static long touched(long x) {
  static long total;
  return total += x;
}

__attribute__((noinline)) static double
many_of_each(triple t, long a, long b, long c, long d, long e, long f, double g, double h,
             float i, double j, long k, int l, short m, double n) {
  double sum = 0;
  for (int round = 0; round < 3; round++) {
    long x = touched(round), y = touched(round + 1), z = touched(round + 2);
    sum += a * 1 + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + k * 7 + l * 8 + m * 9;
    sum += g * 10 + h * 11 + i * 12 + j * 13 + n * 14;
    sum += t.a * 15 + t.b * 16 + t.c * 17 + x * 18 + y * 19 + z * 20;
    touched((long)sum);
    sum -= a + b * c - d * e + f - k + l - m;
    sum -= g * h - i * j + n;
  }
  return sum;
}

__attribute__((noinline)) static triple made(long a, double b, long c, float d, long e, long f,
                                             long g, long h, double i) {
  long x = touched(a), y = touched(c), z = touched(e);
  triple t = {a + c * 2 + (long)b + x, e + f * 2 + g * 3 + (long)d + y, h + (long)i + z};
  touched(t.a);
  t.a += a - c + e - f + g - h;
  t.b += (long)(b * 8 - d * 4 + i * 2);
  return t;
}

int main(void) {
  triple t = made(1, 2.5, 3, 4.25f, 5, 6, 7, 8, 9.75);
  printf("%ld %ld %ld\n", t.a, t.b, t.c);
  printf("%.3f\n", many_of_each(t, -1, 2, -3, 4, -5, 6, 7.5, -8.25, 9.5f, -10.125, 11, -12, 13, -14.5));
  printf("%ld\n", touched(0));
}
