int printf(const char *, ...);

static const int program[] = {1, 2, 1, 3, 0};

static int run(int budget) {
  static void *const handlers[] = {&&halt, &&increment, &&doubled, &&repeat};
  int value = 1, at = 0;
  goto *handlers[program[at++]];
increment:
  value++;
  goto *handlers[program[at++]];
doubled:
  value *= 2;
  goto *handlers[program[at++]];
repeat:
  if (budget-- > 0)
    at = 0;
  goto *handlers[program[at++]];
halt:
  return value;
}

static int choose(int second) {
  goto *(second ? &&b : &&a);
a:
  return 10;
b:
  return 20;
}

int main(void) {
  printf("%d\n", run(3));
  printf("%d %d\n", choose(0), choose(1));
  return 0;
}
