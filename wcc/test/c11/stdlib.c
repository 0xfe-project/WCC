#include <stdlib.h>
int main(void) {
  int *p = calloc(4, sizeof *p); p[2] = atoi("7");
  p = realloc(p, 64); div_t d = div(17, 5); ldiv_t l = ldiv(-17, 5);
  char *end; double x = strtod("1.5e3z", &end); float f = strtof("2.25", 0);
  if (p[2] != 7 || p[1] || d.quot != 3 || d.rem != 2 || l.quot != -3 || l.rem != -2 || x != 1500 || *end != 'z' || f != 2.25f || strtoull("ff", 0, 16) != 255) exit(EXIT_FAILURE);
  free(p); return MB_CUR_MAX >= 1 ? EXIT_SUCCESS : 2; }
