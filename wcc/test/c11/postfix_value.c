int printf(const char *, ...);

struct fields {
  unsigned three : 3;
  signed int four : 4;
  _Bool flag : 1;
  double real;
};

static struct fields shared = {7, 7, 1, 0.1};
static double reals[2] = {0.1, 0.3};
static _Bool truths[2] = {1, 0};

static int calls;
static int next_index(void) { return calls++; }

static int narrow_parameters(unsigned char byte, short half, _Bool truth) {
  int before = byte++ + half-- + truth++;
  return before * 1000 + byte + half + truth;
}

int main(void) {
  _Bool truth = 1;
  _Bool falsehood = 0;
  float single = 0.1f;
  double real = 0.1;
  unsigned char byte = 255;
  signed char small = -128;
  int numbers[4] = {10, 20, 30, 40};
  int *cursor = numbers;
  volatile int watched = 5;

  int truth_before = truth++;
  int falsehood_before = falsehood++;
  float single_before = single++;
  double real_before = real--;
  int byte_before = byte++;
  int small_before = small--;
  int first = *cursor++;
  int second = *cursor--;
  int watched_before = watched++;
  printf("%d %d %d %d\n", truth_before, truth, falsehood_before, falsehood);
  printf("%.9g %.9g %.17g %.17g\n", single_before, single, real_before, real);
  printf("%d %d %d %d\n", byte_before, byte, small_before, small);
  printf("%d %d %d %d %d\n", first, second, *cursor, watched_before, watched);

  int three_before = shared.three++;
  int four_before = shared.four++;
  int flag_before = shared.flag++;
  double field_before = shared.real++;
  printf("%d %d %d %d %d %d\n", three_before, shared.three, four_before, shared.four, flag_before,
         shared.flag);
  printf("%.17g %.17g\n", field_before, shared.real);

  double element_before = reals[next_index()]++;
  int truth_element_before = truths[next_index()]++;
  printf("%.17g %.17g %d %d %d\n", element_before, reals[0], truth_element_before, truths[1], calls);
  printf("%d %d\n", narrow_parameters(255, -32768, 1), narrow_parameters(0, 0, 0));
  return 0;
}
