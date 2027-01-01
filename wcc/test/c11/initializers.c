int printf(const char *, ...);

struct Point {
  int x, y;
};
struct Anonymous {
  int kind;
  union {
    int i;
    float f;
  };
  struct {
    int a, b;
  };
};
struct Fields {
  int low : 3;
  int : 5;
  int high : 4;
  int : 0;
  int rest;
};
union Vector {
  struct {
    int x, y;
  };
  int v[2];
};
struct Nested {
  struct Point p[2];
  int z;
};

static struct Anonymous global_anonymous = {.kind = 1, .i = 2, .b = 4};
static struct Fields global_fields = {1, 2, 3};
static union Vector global_vector = {.x = 1, .y = 2,};
static char *names[2][2] = {"a", "b", "c", "d"};
static struct {
  char *name[2];
  int k;
} elided = {"x", "y", 3};
static struct Nested continued = {.p[0].x = 1, 2, 3, 4, 5};
static struct Nested overridden = {.p[1].y = 7, .p[0] = {1, 2}, 6, .z = 8};

static struct Point from_literal = (struct Point){1, 2};
static struct Point parenthesized = ((struct Point){3, 4});
static struct Point several[2] = {(struct Point){5, 6}, (struct Point){7, 8}};
static int counted[] = (int[]){1, 2, 3};
static __int128 negative_wide = -5;

static void print_point(struct Point p) {
  printf("(%d %d) ", p.x, p.y);
}

static void print_nested(struct Nested n) {
  print_point(n.p[0]);
  print_point(n.p[1]);
  printf("%d\n", n.z);
}

struct Pair {
  int a, b;
};
static void dirty_the_stack(void) {
  volatile int junk[64];
  for (int i = 0; i < 64; i++)
    junk[i] = 0x5a5a5a5a;
}
static void unsized_local_arrays(void) {
  struct Pair x[] = {[1].b = 1};
  struct Pair y[] = {[2].a = 7, [0] = {3}};
  printf("%d: %d %d %d %d\n", (int)(sizeof x / sizeof *x), x[0].a, x[0].b, x[1].a, x[1].b);
  printf("%d: %d %d %d %d %d %d\n", (int)(sizeof y / sizeof *y), y[0].a, y[0].b, y[1].a, y[1].b, y[2].a, y[2].b);
}

int main(void) {
  dirty_the_stack();
  unsized_local_arrays();
  struct Anonymous anonymous = {.kind = 1, .f = 2.5f, .a = 3};
  printf("%d %d %d %d\n", global_anonymous.kind, global_anonymous.i, global_anonymous.a, global_anonymous.b);
  printf("%d %g %d %d\n", anonymous.kind, anonymous.f, anonymous.a, anonymous.b);

  struct Fields fields = {-1, -2, -3};
  printf("%d %d %d\n", global_fields.low, global_fields.high, global_fields.rest);
  printf("%d %d %d\n", fields.low, fields.high, fields.rest);

  union Vector vector = {.v = {3, 4},};
  printf("%d %d %d %d\n", global_vector.v[0], global_vector.v[1], vector.x, vector.y);

  printf("%s%s%s%s %s%s%d\n", names[0][0], names[0][1], names[1][0], names[1][1],
         elided.name[0], elided.name[1], elided.k);
  print_nested(continued);
  print_nested(overridden);

  struct Point seed = {1, 2};
  struct Nested partly = {.p[0] = seed, .p[0].y = 9, .p[1].x = 5, .p[1] = {.y = 6}};
  print_nested(partly);

  static struct Point local_static = (struct Point){9, 10};
  print_point(from_literal);
  print_point(parenthesized);
  print_point(several[1]);
  print_point(local_static);
  printf("%d\n", (int)(sizeof counted / sizeof *counted));

  char picked[3] = {"abc"[1], "abc"[0]};
  printf("%s %lld\n", picked, (long long)(negative_wide >> 64));
  return 0;
}
