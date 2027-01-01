#include "shared.h"
int printf(const char *, ...);

ALIGNED_OBJECTS(program)

int replaceable(void) { return 2; }
struct pair replaceable_pair(void) { return (struct pair){2, 2}; }
void may_return(void) {}
static int twice(int x) { return x + 1000; }

int main(void) {
  int incremented = increment(2);
  printf("%d %d %d\n", incremented, counter, twice(1));
  printf("%s %s %s %d %d\n", names[0], names[1], names[2], table[0](21), table[1](21));
  printf("%d\n", narrow(250, -1, 300, 1));
  struct pair p = make_pair(3, -4);
  struct quad q = make_quad(p, 5);
  struct dozen d = make_dozen(q, 7);
  for (int i = 0; i < 12; i++)
    printf("%ld ", d.f[i]);
  printf("| %ld\n", q.f[0]);
  struct mixed m = make_mixed((struct floats){{1.5f, 2.5f, 3.5f}}, (struct mixed){2.0f, 40, 0.25});
  printf("%g %d %g\n", m.x, m.y, m.z);
  d.f[11] = 9;
  printf("%ld %ld\n", many(1, 2, 3, 4, 5.5f, 6.5, 7, 8, 9, 10, 11, d, p, 12), d.f[0]);
  printf("%d\n", variadic());
  printf("%d %s\n", replaceable(), file_static());
  printf("%d %ld %d\n", replaceable_through_library(), replaceable_pair_through_library(), after_may_return());
  printf("%d %d\n", emitted_once(5), either_copy(5));
  printf("%d %d %d\n", MISALIGNMENT(program), MISALIGNMENT(library), library_misalignment());
  return 0;
}
