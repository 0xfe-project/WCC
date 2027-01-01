int printf(const char *, ...);

static int sum(int n, int a[n]) {
  int s = 0;
  for (int i = 0; i < n; i++)
    s += a[i];
  return s;
}
static int weigh(int n, int m, int a[n][m]) {
  int s = 0;
  for (int i = 0; i < n; i++)
    for (int j = 0; j < m; j++)
      s += a[i][j] * (i + 1);
  return s * 100 + (int)sizeof(a[0]);
}
int prototype_only(int n, int (*a)[n], int b[*], int c[static const 2], int d[const]);
int prototype_only(int n, int (*a)[n], int b[], int c[], int d[]) {
  return a[1][0] * 1000 + b[0] * 100 + c[1] * 10 + d[2];
}

int old_style(a, b, c, d)
  int a;
  char *b, c;
  float d;
{
  return a + b[0] + c * 1000 + (int)(d * 4);
}
int unprototyped();
static int call_through(int (*f)()) {
  return f(1, 2, 3);
}
static int digits(int a, int b, int c) {
  return a * 100 + b * 10 + c;
}

static int apply(int (int), int);
static int apply(int f(int), int v) {
  return f(v);
}
typedef int Unary(int);
static Unary twice;
static int twice(int x) {
  return 2 * x;
}

static int parameter_tags(struct Local { int a, b; } *s, enum Choice { FIRST = 4, SECOND } choice) {
  struct Local copy = *s;
  enum Choice other = SECOND;
  return copy.a * 100 + copy.b * 10 + other - choice;
}
struct Local {
  char only;
};

int counter = 1, bump(int), *counter_address = &counter;
int bump(int by) {
  return counter += by;
}

typedef int Wide __attribute__((aligned(16)));
struct Attributed {
  char a;
  int b __attribute__((aligned(16)));
  char c __attribute__((unused));
  short d __attribute__((packed));
  _Static_assert(sizeof(int) == 4, "int");
  int e;
};

__extension__ typedef long long Long;
static __inline int inlined(__const int *__restrict p, __volatile int v, __signed char s) {
  return *p + v + s + (int)__alignof(int);
}

int main(void) {
  int grid[2][3] = {{1, 2, 3}, {4, 5, 6}};
  printf("%d %d %d\n", sum(3, grid[1]), weigh(2, 3, grid), prototype_only(3, grid, grid[0], grid[0], grid[0]));
  printf("%d %d %d\n", old_style(1, "a", 2, 1.5f), unprototyped(3, 4.5f, (char)-1), call_through(digits));
  printf("%d\n", apply(twice, 21));
  printf("%d %d\n", parameter_tags((void *)grid[1], 4), (int)sizeof(struct Local));

  int local = 1, unprototyped(), other = 2;
  printf("%d %d %d\n", local + other, bump(4), *counter_address);

  int aligned __attribute__((aligned(16))) = 1, plain __attribute__((unused)) = 2;
  static _Alignas(16) char first[3], second[3];
  static _Thread_local int per_thread = 5;
  per_thread++;
  printf("%d %d %d %d\n", (int)((unsigned long)&aligned % 16), (int)((unsigned long)first % 16),
         (int)((unsigned long)second % 16), per_thread + plain);
  printf("%d %d %d\n", (int)_Alignof(Wide), (int)sizeof(struct Attributed), (int)sizeof(Long));
  printf("%d\n", inlined(&local, 2, -3));
  return 0;
}

int unprototyped(int a, double b, int c) {
  return a * 100 + (int)(b * 10) + c;
}
