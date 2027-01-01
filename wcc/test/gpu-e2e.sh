#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C

DIR="$(cd "$(dirname "$0")/.." && pwd)"
WCC="${WCC:-$DIR/wcc}"
AOT="${WCC_AOT:-$(dirname "$WCC")/wcc-aot}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

# 1. Single-file CPU+GPU AOT program mixing njvm_kernel, njvm_shared,
#    workgroup builtins, auto H2D/D2H, explicit njvm_gpu_buf_t residency,
#    and >128B parameter BDA fallback.
cat > "$TMP/gpu_e2e.c" <<'EOF'
#include <njvm_gpu.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

NJVM_SHARED
float s_tile[64];

void add1_after_main(int32_t *buf, uint32_t n);

NJVM_KERNEL(64, 1, 1)
void saxpy_kernel(float a, const float *x, float *y, uint32_t n) {
  uint32_t gid = __builtin_njvm_global_id_x();
  if (gid >= n)
    return;
  y[gid] = a * x[gid] + y[gid];
}

NJVM_KERNEL(64, 1, 1)
void shared_workgroup_kernel(const float *in, float *out, uint32_t n) {
  uint32_t gid = __builtin_njvm_global_id_x();
  uint32_t lid = __builtin_njvm_local_id_x();
  uint32_t wid = __builtin_njvm_workgroup_id_x();
  uint32_t wgs = __builtin_njvm_workgroup_size_x();
  uint32_t nwg = __builtin_njvm_num_workgroups_x();
  s_tile[lid] = (gid < n) ? in[gid] : 0.0f;
  __builtin_njvm_workgroup_barrier();
  if (gid < n) {
    uint32_t partner = lid ^ 1u;
    out[gid] = (s_tile[lid] + s_tile[partner]) + (float)(wid * wgs + nwg);
  }
}

NJVM_KERNEL(64, 1, 1)
void large_params_kernel(
    uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
    uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7,
    uint64_t a8, uint64_t a9, uint64_t a10, uint64_t a11,
    uint64_t a12, uint64_t a13, uint64_t a14, uint64_t a15,
    uint64_t *out, uint32_t n) {
  uint32_t gid = __builtin_njvm_global_id_x();
  if (gid >= n)
    return;
  uint64_t base = a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7 +
                  a8 + a9 + a10 + a11 + a12 + a13 + a14 + a15;
  out[gid] = base + (uint64_t)gid;
}

int main(void) {
  if (!njvm_gpu_available()) {
    const char *req = getenv("NJVM_REQUIRE_GPU_RT");
    if (req && req[0] == '1') {
      fprintf(stderr, "gpu-e2e: NJVM_REQUIRE_GPU_RT=1 but no GPU device available\n");
      return 2;
    }
    fprintf(stderr, "gpu-e2e: no GPU device available, skipping execution\n");
    return 77;
  }

  enum { N = 256 };
  const uint32_t gx = (N + 63u) / 64u;
  const float alpha = 2.5f;

  /* Case A: auto H2D/D2H with host stack arrays */
  float hx[N], hy[N], ref_y[N];
  for (uint32_t i = 0; i < N; i++) {
    hx[i] = (float)(i + 1u);
    hy[i] = (float)(i * 3u);
    ref_y[i] = alpha * hx[i] + hy[i];
  }
  int32_t rc = njvm_gpu_dispatch(
      saxpy_kernel, gx, 1u, 1u,
      NJVM_GPU_VAL(alpha),
      NJVM_GPU_IN(hx),
      NJVM_GPU_INOUT(hy),
      NJVM_GPU_VAL((uint32_t)N));
  if (rc != NJVM_GPU_OK) {
    fprintf(stderr, "saxpy auto dispatch failed: %d\n", rc);
    return 10;
  }
  for (uint32_t i = 0; i < N; i++) {
    if (hy[i] != ref_y[i]) {
      fprintf(stderr, "saxpy auto mismatch at %u: got=%f ref=%f\n", i, hy[i], ref_y[i]);
      return 11;
    }
  }

  /* Case B: explicit njvm_gpu_buf_t device residency across 2 dispatches */
  uint64_t bytes = (uint64_t)N * sizeof(float);
  njvm_gpu_buf_t bx = {0}, by = {0};
  if (njvm_gpu_buf_alloc(bytes, &bx) != NJVM_GPU_OK ||
      njvm_gpu_buf_alloc(bytes, &by) != NJVM_GPU_OK) {
    fprintf(stderr, "njvm_gpu_buf_alloc failed\n");
    return 20;
  }
  for (uint32_t i = 0; i < N; i++) {
    hx[i] = (float)(i * 2u + 1u);
    hy[i] = (float)(500 - (int)i);
    ref_y[i] = alpha * hx[i] + hy[i];
    ref_y[i] = alpha * hx[i] + ref_y[i];
  }
  if (njvm_gpu_buf_upload(&bx, hx, bytes, 0u) != NJVM_GPU_OK ||
      njvm_gpu_buf_upload(&by, hy, bytes, 0u) != NJVM_GPU_OK) {
    fprintf(stderr, "njvm_gpu_buf_upload failed\n");
    return 21;
  }
  rc = njvm_gpu_dispatch(
      saxpy_kernel, gx, 1u, 1u,
      NJVM_GPU_VAL(alpha), NJVM_GPU_BUF(bx), NJVM_GPU_BUF(&by), NJVM_GPU_VAL((uint32_t)N));
  if (rc != NJVM_GPU_OK) {
    fprintf(stderr, "resident dispatch 1 failed: %d\n", rc);
    return 22;
  }
  rc = njvm_gpu_dispatch(
      saxpy_kernel, gx, 1u, 1u,
      NJVM_GPU_VAL(alpha), NJVM_GPU_BUF(&bx), NJVM_GPU_BUF(by), NJVM_GPU_VAL((uint32_t)N));
  if (rc != NJVM_GPU_OK) {
    fprintf(stderr, "resident dispatch 2 failed: %d\n", rc);
    return 23;
  }
  float got[N];
  if (njvm_gpu_buf_download(&by, got, bytes, 0u) != NJVM_GPU_OK) {
    fprintf(stderr, "njvm_gpu_buf_download failed\n");
    return 24;
  }
  for (uint32_t i = 0; i < N; i++) {
    if (got[i] != ref_y[i]) {
      fprintf(stderr, "resident mismatch at %u: got=%f ref=%f\n", i, got[i], ref_y[i]);
      return 25;
    }
  }
  njvm_gpu_buf_free(&bx);
  njvm_gpu_buf_free(&by);

  /* Case C: njvm_shared + workgroup builtins + heap pointers with explicit byte size */
  float *pin = (float *)malloc(bytes);
  float *pout = (float *)malloc(bytes);
  for (uint32_t i = 0; i < N; i++) {
    pin[i] = (float)(i + 10u);
    pout[i] = -1.0f;
  }
  rc = njvm_gpu_dispatch(
      shared_workgroup_kernel, gx, 1u, 1u,
      NJVM_GPU_IN(pin, bytes),
      NJVM_GPU_OUT(pout, bytes),
      NJVM_GPU_VAL((uint32_t)N));
  if (rc != NJVM_GPU_OK) {
    fprintf(stderr, "shared_workgroup_kernel failed: %d\n", rc);
    return 30;
  }
  for (uint32_t i = 0; i < N; i++) {
    uint32_t wid = i / 64u;
    uint32_t lid = i % 64u;
    uint32_t partner = wid * 64u + (lid ^ 1u);
    float expected = (pin[i] + pin[partner]) + (float)(wid * 64u + gx);
    if (pout[i] != expected) {
      fprintf(stderr, "shared mismatch at %u: got=%f expected=%f\n", i, pout[i], expected);
      return 31;
    }
  }
  free(pin);
  free(pout);

  /* Case D: >128B parameter block (PhysicalStorageBuffer64 BDA fallback) */
  uint64_t lout[64];
  for (uint32_t i = 0; i < 64u; i++)
    lout[i] = 0u;
  rc = njvm_gpu_dispatch(
      large_params_kernel, 1u, 1u, 1u,
      NJVM_GPU_VAL((uint64_t)1), NJVM_GPU_VAL((uint64_t)2),
      NJVM_GPU_VAL((uint64_t)3), NJVM_GPU_VAL((uint64_t)4),
      NJVM_GPU_VAL((uint64_t)5), NJVM_GPU_VAL((uint64_t)6),
      NJVM_GPU_VAL((uint64_t)7), NJVM_GPU_VAL((uint64_t)8),
      NJVM_GPU_VAL((uint64_t)9), NJVM_GPU_VAL((uint64_t)10),
      NJVM_GPU_VAL((uint64_t)11), NJVM_GPU_VAL((uint64_t)12),
      NJVM_GPU_VAL((uint64_t)13), NJVM_GPU_VAL((uint64_t)14),
      NJVM_GPU_VAL((uint64_t)15), NJVM_GPU_VAL((uint64_t)16),
      NJVM_GPU_OUT(lout), NJVM_GPU_VAL(64u));
  if (rc != NJVM_GPU_OK) {
    fprintf(stderr, "large_params_kernel failed: %d\n", rc);
    return 40;
  }
  for (uint64_t i = 0; i < 64u; i++) {
    if (lout[i] != 136u + i) {
      fprintf(stderr, "large_params mismatch at %llu\n", (unsigned long long)i);
      return 41;
    }
  }

  /* Case E: kernel defined after main() */
  int32_t vals[64];
  for (int i = 0; i < 64; i++)
    vals[i] = i * 3;
  rc = njvm_gpu_dispatch(
      add1_after_main, 1u, 1u, 1u, NJVM_GPU_INOUT(vals), NJVM_GPU_VAL(64u));
  if (rc != NJVM_GPU_OK) {
    fprintf(stderr, "add1_after_main failed: %d\n", rc);
    return 50;
  }
  for (int i = 0; i < 64; i++) {
    if (vals[i] != i * 3 + 1) {
      fprintf(stderr, "add1_after_main mismatch at %d: got=%d\n", i, vals[i]);
      return 51;
    }
  }

  printf("gpu-e2e: all 5 single-file GPU cases passed (max_err=0)\n");
  return 0;
}

NJVM_KERNEL(64, 1, 1)
void add1_after_main(int32_t *buf, uint32_t n) {
  uint32_t gid = __builtin_njvm_global_id_x();
  if (gid < n)
    buf[gid] = buf[gid] + 1;
}
EOF

# 2. Verify cross-target Fat Object embedding (.nir stays cross-platform;
#    Linux/Windows embed SPIR-V only; macOS embeds MSL only).
cat > "$TMP/fat_check.c" <<'EOF'
#include <njvm_gpu.h>
NJVM_KERNEL(64, 1, 1)
void scale_k(float s, float *a, unsigned int n) {
  unsigned int gid = __builtin_njvm_global_id_x();
  if (gid < n)
    a[gid] = a[gid] * s;
}
int main(void) {
  float v[64];
  for (int i = 0; i < 64; i++)
    v[i] = (float)i;
  return njvm_gpu_dispatch(
      scale_k, 1u, 1u, 1u, NJVM_GPU_VAL(2.0f), NJVM_GPU_INOUT(v), NJVM_GPU_VAL(64u));
}
EOF

"$WCC" --target=linux-x86_64 --emit-njvm "$TMP/fat_check.c" -o "$TMP/fat_linux.nir"
"$WCC" --target=darwin-arm64 --emit-njvm "$TMP/fat_check.c" -o "$TMP/fat_darwin.nir"
"$WCC" --target=windows-x86_64 --emit-njvm "$TMP/fat_check.c" -o "$TMP/fat_win.nir"
"$AOT" -O1 -c "$TMP/fat_linux.o" < "$TMP/fat_linux.nir"
"$AOT" -O1 -c "$TMP/fat_darwin.o" < "$TMP/fat_darwin.nir"
"$AOT" -O1 -c "$TMP/fat_win.obj" < "$TMP/fat_win.nir"

python3 - "$TMP" <<'PY'
import sys
from pathlib import Path

tmp = Path(sys.argv[1])
spv_magic = bytes.fromhex("03022307")

def inspect(name):
    data = (tmp / name).read_bytes()
    return (spv_magic in data, b"metal_stdlib" in data, b"__njvm_gpu_desc_scale_k" in data)

for nir in ("fat_linux.nir", "fat_darwin.nir", "fat_win.nir"):
    has_spv, has_msl, has_desc = inspect(nir)
    assert not has_spv and not has_msl, f"{nir} must not embed SPIR-V or MSL"
    assert has_desc, f"{nir} missing descriptor reference"

has_spv, has_msl, has_desc = inspect("fat_linux.o")
assert has_spv and not has_msl and has_desc, f"fat_linux.o bad embed: {(has_spv, has_msl, has_desc)}"

has_spv, has_msl, has_desc = inspect("fat_darwin.o")
assert not has_spv and has_msl and has_desc, f"fat_darwin.o bad embed: {(has_spv, has_msl, has_desc)}"

has_spv, has_msl, has_desc = inspect("fat_win.obj")
assert has_spv and not has_msl and has_desc, f"fat_win.obj bad embed: {(has_spv, has_msl, has_desc)}"
print("gpu-e2e: cross-target Fat Object audit passed (ELF+SPIR-V, Mach-O+MSL, COFF+SPIR-V)")
PY

# 3. Verify pure CPU binary linked with default libnjvm_gpu_rt.a has zero GPU symbols
#    and zero binary size increase compared to linking without libnjvm_gpu_rt.a.
cat > "$TMP/pure_cpu.c" <<'EOF'
#include <stdio.h>
int fib(int n) { return n <= 1 ? n : fib(n - 1) + fib(n - 2); }
int main(void) { printf("fib=%d\n", fib(10)); return 0; }
EOF

mkdir -p "$TMP/no_rt"
cp "$WCC" "$AOT" "$TMP/no_rt/"
"$WCC" --target=native -O2 "$TMP/pure_cpu.c" -o "$TMP/cpu_with_rt"
"$TMP/no_rt/wcc" --target=native -O2 "$TMP/pure_cpu.c" -o "$TMP/cpu_no_rt"

size_with=$(wc -c < "$TMP/cpu_with_rt" | tr -d '[:space:]')
size_no=$(wc -c < "$TMP/cpu_no_rt" | tr -d '[:space:]')
if [ "$size_with" -ne "$size_no" ]; then
  echo "FAIL: pure CPU binary grew with libnjvm_gpu_rt.a ($size_no -> $size_with bytes)" >&2
  exit 1
fi
if nm -aC "$TMP/cpu_with_rt" | grep -Eiq 'njvm_gpu|rustc|rust_begin'; then
  echo "FAIL: pure CPU binary retained GPU/Rust runtime symbols" >&2
  exit 1
fi
echo "gpu-e2e: pure CPU dead-stripping audit passed ($size_with bytes == $size_no bytes, 0 GPU symbols)"

# 4. Compile and run single-file CPU+GPU executable on host GPU (lavapipe on Linux, Metal on macOS).
"$WCC" --target=native -O2 "$TMP/gpu_e2e.c" -o "$TMP/gpu_e2e"
rc=0
"$TMP/gpu_e2e" || rc=$?
if [ "$rc" -eq 77 ]; then
  echo "gpu-e2e: skipped runtime dispatch (no GPU device)"
  exit 0
fi
if [ "$rc" -ne 0 ]; then
  echo "FAIL: gpu_e2e exited with $rc" >&2
  exit "$rc"
fi
echo "gpu-e2e.sh: PASS"
