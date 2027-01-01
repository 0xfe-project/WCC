typedef struct { long f[3]; } S;
typedef struct { double x, y; long n; } D;

static long digits(S s) { return s.f[0] * 100 + s.f[1] * 10 + s.f[2]; }
long pair(S a, S b, long n) { return digits(a) * 10000 + digits(b) * 10 + n; }

long kept(S a, S b, long n) { __attribute__((musttail)) return pair(a, b, n); }
long swapped(S a, S b, long n) { __attribute__((musttail)) return pair(b, a, n); }
long doubled(S a, S b, long n) { __attribute__((musttail)) return pair(b, b, n); }

static S step(S a, S b) { return (S){{b.f[2], a.f[0], (b.f[1] + 1) % 10}}; }
long rotated(S a, S b, long n) {
  if (!n) return pair(a, b, n);
  __attribute__((musttail)) return rotated(step(a, b), a, n - 1);
}
static long rotated_by_loop(S a, S b, long n) {
  for (; n; n--) {
    S next = step(a, b);
    b = a;
    a = next;
  }
  return pair(a, b, n);
}

long spread(long a, long b, long c, long d, long e, long f, long g, S s, long h, D t) {
  return (digits((S){{a, b, c}}) * 1000 + digits((S){{d, e, f}})) * 100 + g * 10 + h +
         digits(s) * 100000000 + (long)(t.x * 2 + t.y * 4) + t.n;
}
long shifted(long a, long b, long c, long d, long e, long f, S s, long g, D t, long h) {
  __attribute__((musttail)) return spread(f, e, d, c, b, a, h, s, g, t);
}

long last(S s) { return digits(s); }
long changed(S s) {
  s.f[1] = 7;
  __attribute__((musttail)) return last(s);
}

int main(void) {
  S a = {{1, 2, 3}}, b = {{4, 5, 6}};
  long (*volatile through)(S, S, long) = swapped;
  if (kept(a, b, 1) != 1234561) return 1;
  if (through(a, b, 2) != 4561232) return 2;
  if (doubled(a, b, 3) != 4564563) return 3;
  if (rotated(a, b, 1000001) != rotated_by_loop(a, b, 1000001)) return 4;
  if (shifted(1, 2, 3, 4, 5, 6, a, 7, (D){1.5, 2.5, 8}, 9) != 12365432197 + 13 + 8) return 5;
  if (changed(a) != 173 || digits(a) != 123) return 6;
  return 0;
}
