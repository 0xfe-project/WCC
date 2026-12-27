#include <stdint.h>

typedef struct { uint64_t a; uint64_t b; } S16;
typedef struct { double x; double y; } D16;
typedef struct { int32_t k; double v; } M16;
typedef struct { uint64_t a; uint64_t b; uint64_t c; } S24;

__uint128_t wcc_add_u128(__uint128_t x, __uint128_t y) { return x + y; }
__uint128_t wcc_div_u128(__uint128_t x, __uint128_t y) { return x / y; }
__uint128_t wcc_shl_u128(__uint128_t x, __uint128_t sh) { return x << sh; }
__uint128_t wcc_shr_u128(__uint128_t x, __uint128_t sh) { return x >> sh; }

S16 wcc_make_s16(S16 p, uint64_t delta) {
  S16 r = { p.a + delta, p.b ^ delta };
  return r;
}

D16 wcc_add_d16(D16 p, D16 q) {
  D16 r = { p.x + q.x, p.y - q.y };
  return r;
}

M16 wcc_mix_m16(M16 p, int32_t dk, double dv) {
  M16 r = { p.k + dk, p.v * dv };
  return r;
}

S24 wcc_make_s24(S24 p, uint64_t d) {
  S24 r = { p.a + d, p.b + d * 2, p.c + d * 3 };
  return r;
}

S16 wcc_local_chain(S16 p) {
  S16 mid = wcc_make_s16(p, 10);
  return wcc_make_s16(mid, 5);
}
