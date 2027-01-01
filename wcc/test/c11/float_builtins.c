int printf(const char *, ...);

static double infinite = __builtin_inf(), huge = __builtin_huge_val(), magnitude = __builtin_fabs(-2.5);
static float infinite_float = __builtin_inff(), nan_float = __builtin_nanf("");

int main(void) {
  volatile double d = -1.5;
  volatile float f = -2.5f;
  volatile long double l = -3.5L;
  printf("%g %g %g\n", __builtin_fabs(d), __builtin_fabsf(f), (double)__builtin_fabsl(l));
  printf("%g %g %g %g %d\n", infinite, huge, magnitude, infinite_float, nan_float != nan_float);
  printf("%g %g %g\n", (double)__builtin_infl(), (double)__builtin_huge_valf(), (double)__builtin_huge_vall());
  printf("%d %d\n", __builtin_isnan(__builtin_nan("")), __builtin_isnan(__builtin_nanl("")));
  printf("%d %d\n", __builtin_signbit(__builtin_fabs(-0.0 * d * d)), __builtin_fabs(-1) == 1.0);
  printf("%d %d\n", (int)sizeof(__builtin_fabsf(d)), (int)sizeof(__builtin_fabs(f)));
  return 0;
}
