#include <stdint.h>
#include <stdio.h>

static void check_eq(const char *label, long long got, long long want) {
  if (got != want) {
    printf("FAIL %s: got=%lld (0x%llx) want=%lld (0x%llx)\n",
           label, got, (unsigned long long)got, want, (unsigned long long)want);
  } else {
    printf("OK %s: %lld\n", label, got);
  }
}

int main(void) {
  // Use a high base address so both + and - offsets of several GiB stay well
  // inside valid 64-bit pointer arithmetic without allocating real memory.
  uintptr_t base_addr = 0x1000000000ULL; // 64 GiB
  int *p32 = (int *)base_addr;
  long long *p64 = (long long *)base_addr;

  // 1. Unsigned 32-bit indices producing byte offsets > 0x80000000 (2 GiB)
  volatile unsigned int u1 = 0x20000001u; // * 4 = 0x80000004 (2 GiB + 4)
  volatile unsigned int u2 = 0x40000005u; // * 8 = 0x200000028 (8 GiB + 40)
  volatile unsigned int u3 = 0x90000003u; // high bit set, * 4 = 0x24000000c

  check_eq("u32_add_int", (long long)((uintptr_t)(p32 + u1) - base_addr), 0x80000004LL);
  check_eq("u32_idx_int", (long long)((uintptr_t)(&p32[u1]) - base_addr), 0x80000004LL);
  check_eq("u32_comm_int", (long long)((uintptr_t)(u1 + p32) - base_addr), 0x80000004LL);
  check_eq("u32_sub_int", (long long)(base_addr - (uintptr_t)(p32 - u1)), 0x80000004LL);

  check_eq("u32_add_i64", (long long)((uintptr_t)(p64 + u2) - base_addr), 0x200000028LL);
  check_eq("u32_sub_i64", (long long)(base_addr - (uintptr_t)(p64 - u2)), 0x200000028LL);
  check_eq("u32_msb_int", (long long)((uintptr_t)(&p32[u3]) - base_addr), 0x24000000cLL);

  // 2. Signed 32-bit positive and negative indices exceeding +/- 2 GiB
  volatile int s_pos = 0x20000003;    // * 4 = 0x8000000c
  volatile int s_neg = -0x20000003;   // * 4 = -0x8000000c
  volatile int s_neg64 = -0x40000001; // * 8 = -0x200000008

  check_eq("i32_pos_add", (long long)((uintptr_t)(p32 + s_pos) - base_addr), 0x8000000cLL);
  check_eq("i32_neg_add", (long long)((char *)(p32 + s_neg) - (char *)p32), -0x8000000cLL);
  check_eq("i32_neg_idx", (long long)((char *)(&p32[s_neg]) - (char *)p32), -0x8000000cLL);
  check_eq("i32_neg_sub", (long long)((char *)(p32 - s_neg) - (char *)p32), 0x8000000cLL);
  check_eq("i32_neg_i64", (long long)((char *)(p64 + s_neg64) - (char *)p64), -0x200000008LL);
  check_eq("i32_neg_i64_sub", (long long)((char *)(p64 - s_neg64) - (char *)p64), 0x200000008LL);

  // Compound assignment += / -=
  int *q = p32;
  q += u1;
  check_eq("u32_add_assign", (long long)((uintptr_t)q - base_addr), 0x80000004LL);
  q -= u1;
  check_eq("u32_sub_assign", (long long)((uintptr_t)q - base_addr), 0LL);

  // 3. VLA pointer indexing (> 2 GiB positive & negative offsets)
  volatile int cols = 16; // row size = 64 bytes
  int (*vp)[cols] = (int (*)[cols])base_addr;
  volatile unsigned int vu = 0x04000001u; // * 64 = 0x100000040 (4 GiB + 64)
  volatile int vs = -0x04000001;          // * 64 = -0x100000040

  check_eq("vla_u32_add", (long long)((uintptr_t)(vp + vu) - base_addr), 0x100000040LL);
  check_eq("vla_u32_idx", (long long)((uintptr_t)(&vp[vu]) - base_addr), 0x100000040LL);
  check_eq("vla_u32_sub", (long long)(base_addr - (uintptr_t)(vp - vu)), 0x100000040LL);
  check_eq("vla_i32_neg_add", (long long)((char *)(vp + vs) - (char *)vp), -0x100000040LL);
  check_eq("vla_i32_neg_sub", (long long)((char *)(vp - vs) - (char *)vp), 0x100000040LL);

  return 0;
}
