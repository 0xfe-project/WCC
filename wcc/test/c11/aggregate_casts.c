int printf(const char *, ...);

typedef struct { int a, b, c; } Triple;
typedef union { Triple triple; int words[3]; } Words;

static Triple make(int a) {
  return (Triple){a, a + 1, a + 2};
}

int main(void) {
  Triple local = make(10);
  Words words = {local};
  printf("%d %d\n", ((Triple)make(3)).b, ((Triple)local).c);
  printf("%d\n", ((Words)words).words[1]);
  return 0;
}
