int printf(const char *, ...);

static int distance(int n, int rows[][n], int (*end)[n]) {
  return (int)(end - rows);
}

int main(void) {
  int n = 3, m = 2;
  int rows[5][n], cubes[4][m][n];
  int (*p)[n] = rows;
  int (*fixed)[3] = rows;
  printf("%d %d %d\n", (int)(&rows[3] - p), (int)(p - &rows[2]), (int)(&rows[4] - fixed));
  printf("%d %d\n", (int)(&cubes[3] - cubes), (int)(&cubes[1][1] - cubes[0]));
  p += 2;
  p++;
  printf("%d %d %d\n", (int)(p - rows), p > rows, distance(n, rows, p));
  return 0;
}
