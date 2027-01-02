__attribute__((noinline, cold)) int rescue(int *at);

int rarely_rescued(int *at, int count) {
  int sum = 0;
  for (int i = 0; i < count; i++) {
    if (at[i] < 0)
      sum += rescue(at + i);
    sum += at[i];
  }
  return sum;
}
