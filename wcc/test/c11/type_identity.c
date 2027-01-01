int printf(const char *, ...);

#define KIND(x)                                                                \
  _Generic((x), char *: 1, const char *: 2, int *: 3, const int *: 4,          \
           volatile int *: 5, int: 6, unsigned: 7, void *: 8, const void *: 9, default: 0)

struct Shared {
  const char *name;
  const int fixed[2];
  int loose[2];
};
struct Node {
  int value;
  const struct Node *next;
  volatile struct Node *shared;
};
typedef const struct Late Late;
struct Late {
  int a, b;
};
enum Unsigned { ZERO, ONE, TWO, THREE };
enum Signed { MINUS = -1, PLUS = 1 };
struct Packed {
  enum Unsigned u : 2;
  enum Signed s : 2;
};
struct Shape {
  int a;
};

static const Late late = {1, 2};

static void qualifiers(void) {
  const char *text = "x";
  char *writable = 0;
  const int fixed[2] = {0};
  int loose[2];
  volatile int *device = loose;
  int *const pinned = loose;
  struct Shared s = {0};
  const struct Shared *view = &s;
  printf("%d %d %d %d %d %d\n", KIND(text), KIND(writable), KIND(fixed), KIND(loose), KIND(device), KIND(pinned));
  printf("%d %d %d %d\n", KIND(s.name), KIND(s.fixed), KIND(s.loose), KIND(view->loose));
  printf("%d %d %d\n", KIND((const void *)text), KIND("literal"), KIND(fixed[0]));
}

static void conditionals(int yes) {
  struct Shape shape = {5};
  struct Shape *p = &shape;
  const char *text = "x";
  char *writable = 0;
  printf("%d %d\n", (yes ? p : ((void *)0))->a, (yes ? 0 : p) == 0);
  printf("%d %d\n", (!yes ? ((void *)0) : p)->a, *(yes ? &shape.a : 0));
  printf("%d %d %d\n", KIND(yes ? text : writable), KIND(yes ? writable : text), KIND(yes ? (void *)p : &shape.a));
}

int main(void) {
  qualifiers();
  conditionals(1);

  int array[5];
  char grid[3][4];
  int (*whole)[5] = &array;
  printf("%d %d %d\n", (int)(*(&array + 1) - array), (int)sizeof(*&array), (int)sizeof *whole);
  printf("%d %d\n", (int)((char *)(&grid[1] + 1) - (char *)grid), _Generic(&array, int (*)[5]: 1, default: 0));

  struct Node first = {1, 0, 0}, second = {2, &first, &first};
  printf("%d %d %d %d\n", second.next->value, second.shared->value, late.b, (int)sizeof(Late));

  struct Packed packed = {THREE, MINUS};
  enum Unsigned zero = ZERO;
  printf("%d %d %d %d\n", packed.u == THREE, packed.s, zero - 1 < 0, _Generic(zero, unsigned: 1, default: 0));

  struct Shape {
    char c[3];
  };
  printf("%d\n", (int)sizeof(struct Shape));
  {
    struct Shape;
    struct Shape *inner;
    struct Shape {
      long words[3];
      struct Shape *self;
    };
    printf("%d %d\n", (int)sizeof *inner, (int)sizeof *inner->self);
  }
  return 0;
}
