#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

case "$(uname -s)" in
  Linux)
    format=ELF
    symbol_prefix=
    strip_dead=-Wl,--gc-sections
    list_symbols() { nm -aC "$1"; }
    list_dependencies() { readelf -Ws -d "$1"; }
    disassemble() { objdump -d "$1"; }
    separates_functions_and_data() {
      readelf -SW "$1" >"$work/sections"
      grep -q '\.text\.live_helper_fn' "$work/sections"
      grep -q '\.text\.dead_helper_fn' "$work/sections"
      grep -q '\.data\.dead_data' "$work/sections"
    }
    ;;
  Darwin)
    format=Mach-O
    symbol_prefix=_
    strip_dead=-Wl,-dead_strip
    list_symbols() { nm -aC "$1" | without_labels_of_the_programs_own_data; }
    without_labels_of_the_programs_own_data() { grep -vE '^[0-9a-f]+ [dbs] ___wcc_(data|bss|tdata|tbss)$'; }
    list_dependencies() { xcrun otool -L "$1" | tail -n +2; }
    disassemble() { xcrun otool -tV "$1"; }
    separates_functions_and_data() {
      xcrun otool -hv "$1" | grep -q SUBSECTIONS_VIA_SYMBOLS
      nm "$1" >"$work/sections"
      grep -q ' T _live_helper_fn$' "$work/sections"
      grep -q ' T _dead_helper_fn$' "$work/sections"
      grep -q ' D _dead_data$' "$work/sections"
    }
    ;;
  *) echo "NOT RUN: native linking is audited on Linux and macOS, not on $(uname -s)"; exit 77 ;;
esac

check() {
  local name=$1 expected=$2 output=$3 status=0 exe="$work/$1"
  ./wcc --target=native "test/native/$name.c" -o "$exe"
  (cd "$work" && "./$name" hello) >"$work/out" || status=$?
  printf '%s' "$output" >"$work/expected"
  diff -u "$work/expected" "$work/out"
  if ((status != expected)); then echo "$name: exit $status, expected $expected"; exit 1; fi
  list_symbols "$exe" >"$work/nm"
  list_dependencies "$exe" >"$work/dependencies"
  grep -q " T ${symbol_prefix}aot_main$" "$work/nm"
  grep -q " T ${symbol_prefix}main$" "$work/nm"
  if grep -Ei 'jit|wnjr|njvm|wcc|codegen|aot[_-]core|llvm|cranelift|rustc|rust_begin|wasm|compil(er|e_module)' "$work/nm" "$work/dependencies"; then
    echo "$name: compiler/JIT symbol or dependency"; exit 1
  fi
  echo "$name: exit $status, stdout and $format audit passed"
}
check libc 0 $'hello:5:2\n'
check pair 76 ''
check abi 32 $'127.0.0.1\n'
check simd 100 ''
disassemble "$work/simd" >"$work/disasm"
grep -E 'paddd|add[[:space:]]+v[0-9]+[.]4s|add[.]4s[[:space:]]+v[0-9]+' "$work/disasm"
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
separates_functions_and_data "$work/gc.o"
cc "$strip_dead" "$work/gc.o" -o "$work/gc_exe"
"$work/gc_exe"
nm "$work/gc_exe" >"$work/gc_nm"
grep -q " T ${symbol_prefix}live_helper_fn$" "$work/gc_nm"
if grep -q 'dead_helper_fn' "$work/gc_nm"; then echo "gc_sections: dead_helper_fn was NOT stripped"; exit 1; fi
if grep -q 'dead_data' "$work/gc_nm"; then echo "gc_sections: dead_data was NOT stripped"; exit 1; fi
echo "gc_sections (-ffunction-sections -fdata-sections + $strip_dead): passed"
NJVM_OPT_LEVEL=2 ./wcc -c test/native/cold.c -o "$work/cold.o"
disassemble "$work/cold.o" >"$work/cold.s"
awk '/[[:space:]]retq?([[:space:]]|$)/ && !call { returned = 1 }
     /[[:space:]](bl|callq?)[[:space:]]/ { call = 1 }
     END { exit !(returned && call) }' "$work/cold.s"
echo "cold (calls of a cold function come after the path that returns): passed"
