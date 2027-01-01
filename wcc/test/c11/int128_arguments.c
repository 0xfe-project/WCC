int printf(const char *, ...);
typedef unsigned __int128 wide;

static void show(wide first, wide second) {
  printf("%llx %llx\n", (unsigned long long)(first >> 64), (unsigned long long)first);
  printf("%llx %llx\n", (unsigned long long)(second >> 64), (unsigned long long)second);
}

static void (*choose(wide selector))(wide, wide) {
  return selector ? show : 0;
}

static wide a = 3, b = 5;

#define EIGHT_SUMS a + b + a + b + a + b + a + b
#define MANY_SUMS EIGHT_SUMS + EIGHT_SUMS + EIGHT_SUMS + EIGHT_SUMS + EIGHT_SUMS

int main(void) {
  show(a + b, MANY_SUMS);
  show((a + b) << 64, a ? MANY_SUMS : b);
  choose(MANY_SUMS)(a * b, b - a);
  return 0;
}
