int printf(const char *, ...);

int main(void) {
  _Atomic _Bool flag = 1;
  printf("%d", flag++);
  printf(" %d", flag--);
  printf(" %d", flag--);
  printf(" %d\n", flag);

  _Atomic float single = 0.1f;
  _Atomic double wide = 1e-9;
  float single_before = single++;
  double wide_before = wide--;
  printf("%.9g %.17g %.9g %.17g\n", single_before, wide_before, (float)single, (double)wide);

  _Atomic unsigned char narrow = 255;
  _Atomic signed char lowest = -128;
  printf("%d", narrow++);
  printf(" %d", lowest--);
  printf(" %d %d\n", narrow, lowest);

  int numbers[3] = {10, 20, 30};
  _Atomic(int *) at = numbers;
  printf("%d\n", *at++);
  printf("%d\n", *at--);
  printf("%d\n", *at);
  return 0;
}
