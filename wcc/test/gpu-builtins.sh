#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "$0")/.." && pwd)"
WCC="$DIR/wcc"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

cat > "$TMP/gpu_test.c" <<'EOF'
__attribute__((njvm_shared))
int sdata[64];

int helper_add(int x) { return x + 7; }

__attribute__((njvm_kernel(64, 1, 1)))
void test_kernel(float a, float *x, float *y, int *out, unsigned int n) {
  unsigned int gid = __builtin_njvm_global_id_x();
  unsigned int lid = __builtin_njvm_local_id_x();
  unsigned int wid = __builtin_njvm_workgroup_id_x();
  unsigned int gsz = __builtin_njvm_workgroup_size_x();
  unsigned int ng  = __builtin_njvm_num_workgroups_x();
  if (gid >= n) return;
  int (*fn)(int) = helper_add;
  sdata[lid] = fn((int)(gid + wid + gsz + ng));
  __builtin_njvm_workgroup_barrier();
  y[gid] = a * x[gid];
  out[gid] = sdata[lid];
}
EOF

"$WCC" --target=gpu64 -o "$TMP/gpu_test.nir" "$TMP/gpu_test.c"
test -s "$TMP/gpu_test.nir"

if [ -n "${NJVM:-}" ] && [ -x "$NJVM" ]; then
  "$NJVM" --target spirv "$TMP/gpu_test.nir" "$TMP/gpu_test.spv"
  if command -v spirv-val >/dev/null 2>&1; then
    spirv-val --target-env vulkan1.2 "$TMP/gpu_test.spv"
  fi
fi
echo "gpu-builtins.sh: PASS"
