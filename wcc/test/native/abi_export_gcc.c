#include <stdio.h>
#include <stdint.h>

typedef struct { uint64_t a; uint64_t b; } S16;
typedef struct { double x; double y; } D16;
typedef struct { int32_t k; double v; } M16;
typedef struct { uint64_t a; uint64_t b; uint64_t c; } S24;

extern __uint128_t wcc_add_u128(__uint128_t x, __uint128_t y);
extern __uint128_t wcc_div_u128(__uint128_t x, __uint128_t y);
extern __uint128_t wcc_shl_u128(__uint128_t x, __uint128_t sh);
extern __uint128_t wcc_shr_u128(__uint128_t x, __uint128_t sh);
extern S16 wcc_make_s16(S16 p, uint64_t delta);
extern D16 wcc_add_d16(D16 p, D16 q);
extern M16 wcc_mix_m16(M16 p, int32_t dk, double dv);
extern S24 wcc_make_s24(S24 p, uint64_t d);
extern S16 wcc_local_chain(S16 p);

int main(void) {
  __uint128_t x = ((__uint128_t)0x123456789abcdef0ULL << 64) | 0xfedcba9876543210ULL;
  __uint128_t y = ((__uint128_t)1ULL << 64) | 100ULL;
  if (wcc_add_u128(x, y) != x + y) return 1;
  if (wcc_div_u128(x, 0x100000000ULL) != x / 0x100000000ULL) return 2;
  if (wcc_shl_u128((__uint128_t)1, (__uint128_t)49) != ((__uint128_t)1 << 49)) return 8;
  if (wcc_shl_u128((__uint128_t)1, (__uint128_t)70) != ((__uint128_t)1 << 70)) return 9;
  if (wcc_shr_u128(x, (__uint128_t)70) != (x >> 70)) return 10;

  S16 s = wcc_make_s16((S16){100, 0xff}, 7);
  if (s.a != 107 || s.b != (0xff ^ 7)) return 3;

  D16 d = wcc_add_d16((D16){1.5, 10.0}, (D16){2.25, 3.5});
  if (d.x != 3.75 || d.y != 6.5) return 4;

  M16 m = wcc_mix_m16((M16){10, 2.5}, 5, 4.0);
  if (m.k != 15 || m.v != 10.0) return 5;

  S24 big = wcc_make_s24((S24){1, 2, 3}, 10);
  if (big.a != 11 || big.b != 22 || big.c != 33) return 6;

  S16 ch = wcc_local_chain((S16){1, 0});
  if (ch.a != 16 || ch.b != (0xa ^ 0x5)) return 7;

  puts("abi_export: ok");
  return 0;
}
