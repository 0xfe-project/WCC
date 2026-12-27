#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

check() {
  local name=$1 expected=$2 output=$3 status=0 exe="$work/$1"
  ./wcc --target=native "test/native/$name.c" -o "$exe"
  (cd "$work" && "./$name" hello) >"$work/out" || status=$?
  printf '%s' "$output" >"$work/expected"
  diff -u "$work/expected" "$work/out"
  if ((status != expected)); then echo "$name: exit $status, expected $expected"; exit 1; fi
  nm -aC "$exe" >"$work/nm"
  readelf -Ws -d "$exe" >"$work/elf"
  grep -q ' T aot_main$' "$work/nm"
  grep -q ' T main$' "$work/nm"
  if grep -Ei 'jit|wnjr|njvm|wcc|codegen|aot[_-]core|llvm|cranelift|rustc|rust_begin|wasm|compil(er|e_module)' "$work/nm" "$work/elf"; then
    echo "$name: compiler/JIT symbol or dependency"; exit 1
  fi
  echo "$name: exit $status, stdout and ELF audit passed"
}
check libc 0 $'hello:5:2\n'
check pair 76 ''
check abi 32 $'127.0.0.1\n'
check simd 100 ''
objdump -d "$work/simd" >"$work/disasm"
grep -E 'paddd|add[[:space:]]+v[0-9]+[.]4s' "$work/disasm"
./wcc --target=native --emit-njvm test/native/libc.c -o "$work/ir"
./wcc --target=native test/native/libc.c -o "$work/libc.nir"
cmp "$work/ir" "$work/libc.nir"
for lvl in 0 1 2; do
  NJVM_OPT_LEVEL="$lvl" ./wcc -c test/native/abi_export_wcc.c -o "$work/abi_export_o$lvl.o"
  cc test/native/abi_export_gcc.c "$work/abi_export_o$lvl.o" -o "$work/abi_export_o$lvl"
  "$work/abi_export_o$lvl" >"$work/abi_out"
  grep -qx 'abi_export: ok' "$work/abi_out"
done
echo "abi_export (u128 + S16/D16/M16/S24 across O0-O2): passed"
NJVM_OPT_LEVEL=1 ./wcc -c -ffunction-sections -fdata-sections test/native/gc_sections.c -o "$work/gc.o"
readelf -SW "$work/gc.o" | grep -q '\.text\.live_helper_fn'
readelf -SW "$work/gc.o" | grep -q '\.text\.dead_helper_fn'
readelf -SW "$work/gc.o" | grep -q '\.data\.dead_data'
cc -Wl,--gc-sections "$work/gc.o" -o "$work/gc_exe"
"$work/gc_exe"
nm "$work/gc_exe" >"$work/gc_nm"
grep -q ' T live_helper_fn$' "$work/gc_nm"
if grep -q 'dead_helper_fn' "$work/gc_nm"; then echo "gc_sections: dead_helper_fn was NOT stripped"; exit 1; fi
if grep -q 'dead_data' "$work/gc_nm"; then echo "gc_sections: dead_data was NOT stripped"; exit 1; fi
echo "gc_sections (-ffunction-sections -fdata-sections + --gc-sections): passed"
