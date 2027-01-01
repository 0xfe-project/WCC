int printf(const char *, ...);

typedef long long Wide;
typedef int Callee(Wide, Wide, Wide, Wide, Wide, Wide, Wide, Wide, signed char, unsigned short, _Bool, signed char);

static int show(Wide a, Wide b, Wide c, Wide d, Wide e, Wide f, Wide g, Wide h, signed char i, unsigned short j,
                _Bool k, signed char l) {
  printf("%lld %lld %d %d %d %d\n", a, h, i, j, k, l);
  return i + j + k + l;
}

static int forward(Callee *to, Wide b, Wide c, Wide d, Wide e, Wide f, Wide g, Wide h, signed char i,
                   unsigned short j, _Bool k, signed char l) {
  return to(b, c, d, e, f, g, h, b, l, j + 1, !k, i);
}

int main(void) {
  Callee *volatile indirect = show;
  printf("%d\n", show(1, 2, 3, 4, 5, 6, 7, 8, -9, 65535, 1, 12));
  printf("%d\n", indirect(1, 2, 3, 4, 5, 6, 7, 8, -9, 65535, 1, 12));
  printf("%d\n", forward(indirect, 2, 3, 4, 5, 6, 7, 8, -9, 65534, 0, 12));
  return 0;
}
