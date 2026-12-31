int initialised[4] = {1, 2, 3, 4};
int more[4] = {5, 6, 7, 8};
int zero[4];
int more_zeros[4];

__attribute__((noinline)) int sum(void) { return initialised[1] + more[2] + zero[3] + more_zeros[0]; }

__attribute__((noinline)) void fill(int n) {
  zero[3] = n;
  more_zeros[0] = 2 * n;
}

int main(void) {
  int before = sum();
  fill(before);
  return before != 9 || sum() != 36;
}
