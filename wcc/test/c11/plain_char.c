#include <limits.h>
#include <stdio.h>

typedef struct {
  char narrow : 4;
  signed char negative : 4;
  unsigned char positive : 4;
} fields;

static char table[] = {1, -1, '\200', 127};
static volatile char stored = (char)200;

__attribute__((noinline)) static int widened(char c, signed char s, unsigned char u) {
  return c * 10000 + s * 100 + u;
}

__attribute__((noinline)) static char returned(int x) { return x; }

int main(void) {
  fields f = {-1, -1, -1};
  printf("%d %d %d\n", f.narrow, f.negative, f.positive);
  printf("%d %d %d %d\n", table[1], table[2], "\377"[0], '\377');
  printf("%d %d\n", stored, widened(stored, (signed char)stored, (unsigned char)stored));
  printf("%d %d %d\n", returned(-1), returned(300), returned(200) >> 1);
  printf("%d %d %d\n", CHAR_MIN, CHAR_MAX, stored < 0);
  stored += 100;
  printf("%d %d\n", stored, (int)(double)table[2]);
  for (char c = 120; c > 0 && c < 126; c++)
    printf("%d ", c);
  printf("\n%d %d %d\n", _Generic(stored, signed char: 1, unsigned char: 2, char: 3),
         _Generic(+stored, int: 1, unsigned: 2), _Generic(&table[0], char *: 1, default: 2));
}
