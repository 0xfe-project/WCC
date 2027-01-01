int printf(const char *, ...);
int pthread_create(void *, const void *, void *(*)(void *), void *);

struct Counts {
  int plain;
  _Atomic int shared;
  volatile int finished;
};
struct Flexible {
  int n;
  int items[];
};
static struct Flexible flexible = {2, {5, 6}};
static struct Counts counts;

static void *count(void *unused) {
  for (int i = 0; i < 200000; i++) {
    counts.shared++;
    counts.shared += 2;
  }
  __sync_fetch_and_add(&counts.finished, 1);
  return unused;
}

static void postfix(void) {
  double d = 0.1, d_old = d++;
  float f = 16777216.f, f_old = f--;
  _Bool b = 1;
  int b_up = b++, b_down = b--, b_again = b--;
  struct {
    unsigned u : 3;
    int s : 3;
  } bits[2] = {{7, 3}, {1, 1}}, *p = bits;
  int u_old = p++->u++, s_old = bits[0].s++;
  printf("%.17g %.17g %f %f\n", d, d_old, f, f_old);
  printf("%d %d %d %d\n", b_up, b_down, b_again, b);
  printf("%d %d %d %d %d\n", u_old, s_old, bits[0].u, bits[0].s, (int)(p - bits));
}

static void sizes(void) {
  int n = 4;
  typedef int Sized[n];
  n = 9;
  Sized four;
  printf("%d %d\n", (int)sizeof four, (int)sizeof(Sized));
  printf("%d %d %d\n", (int)sizeof(int[]){1, 2, 3}, (int)sizeof(int[]){1, 2, 3}[0], (int)sizeof flexible);
}

static void statement_expressions(void) {
  int i = 0;
  ({
    i = 1;
    if (i)
      i = 2;
  });
  ({
    while (i < 5)
      i++;
  });
  ({ ; });
  ({});
  printf("%d\n", ({ int k = i; k + 1; }));
}

int main(void) {
  void *thread;
  pthread_create(&thread, 0, count, 0);
  count(0);
  while (counts.finished < 2)
    ;
  printf("%d\n", counts.shared);
  postfix();
  sizes();
  statement_expressions();
  return 0;
}
