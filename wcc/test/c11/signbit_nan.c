int printf(const char *, ...);

int main(void) {
  volatile double zero = 0;
  double nan = zero / zero;
  union { double value; unsigned long long bits; } wide = {nan};
  wide.bits |= 1ull << 63;
  union { float value; unsigned bits; } narrow = {(float)nan};
  narrow.bits |= 1u << 31;
  printf("%d %d\n", !!__builtin_signbit(wide.value), !!__builtin_signbit(narrow.value));
  wide.bits &= ~(1ull << 63);
  narrow.bits &= ~(1u << 31);
  printf("%d %d\n", !!__builtin_signbit(wide.value), !!__builtin_signbit(narrow.value));
  printf("%d %d %d\n", !!__builtin_signbit(-zero), !!__builtin_signbit(zero), !!__builtin_signbit(-1.0f / 0.0f));
  return 0;
}
