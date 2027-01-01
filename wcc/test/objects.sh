#!/usr/bin/env bash
set -uo pipefail
export LC_ALL=C
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
host_cc=${CC:-cc}
wcc=${WCC:-./wcc}
fail=0
flags=(-w -g0 -I test/objects/include -DSCALE=3)

"$host_cc" -std=gnu11 "${flags[@]}" -O1 test/objects/main.c test/objects/library.c -o "$work/host" || exit 2
"$work/host" >"$work/expected"

compile() {
  local compiler=$1 level=$2 unit=$3
  shift 3
  if [ "$compiler" = wcc ]; then
    "$wcc" --target=native -c "-O$level" "${flags[@]}" "$@" "test/objects/$unit.c" -o "$work/$unit.o"
  else
    "$host_cc" -std=gnu11 -c "-O$level" "${flags[@]}" "$@" "test/objects/$unit.c" -o "$work/$unit.o"
  fi
}

for level in 0 1 2; do
  for pairing in "wcc wcc" "wcc host" "host wcc"; do
    read -r main_by library_by <<<"$pairing"
    rm -f "$work/program"
    if compile "$main_by" $level main && compile "$library_by" $level library &&
       "$host_cc" "$work/main.o" "$work/library.o" -o "$work/program" &&
       "$work/program" >"$work/out" && diff "$work/expected" "$work/out"; then
      echo "[PASS] main by $main_by, library by $library_by, -O$level"
    else
      echo "[FAIL] main by $main_by, library by $library_by, -O$level"
      fail=1
    fi
  done
done

list_program() {
  compile "$1" 1 foreign_lists -DCALLER && mv "$work/foreign_lists.o" "$work/caller.o" &&
    compile "$2" 1 foreign_lists && "$host_cc" "$work/caller.o" "$work/foreign_lists.o" -o "$work/lists" &&
    "$work/lists"
}
list_program host host >"$work/expected_lists" || exit 2
for pairing in "wcc wcc" "wcc host" "host wcc"; do
  if list_program $pairing >"$work/out" && diff "$work/expected_lists" "$work/out"; then
    echo "[PASS] a va_list made and read by $pairing"
  else
    echo "[FAIL] a va_list made and read by $pairing"
    fail=1
  fi
done

"$wcc" --target=native -c test/objects/unused.c -o "$work/unused.o"
"$host_cc" "$work/unused.o" -o "$work/unused"
if "$work/unused" && ! grep -aq dead "$work/unused.o" && grep -aq 'live table entry' "$work/unused.o" &&
   grep -aq 'used string' "$work/unused.o" && (($(wc -c <"$work/unused.o") < 4096)); then
  echo "[PASS] data no live function names is left out"
else
  echo "[FAIL] data no live function names is left out"
  fail=1
fi

strip_dead=-Wl,--gc-sections
[ "$(uname)" = Darwin ] && strip_dead=-Wl,-dead_strip
"$wcc" --target=native -c test/objects/stripped.c -o "$work/stripped.o"
if "$host_cc" "$strip_dead" "$work/stripped.o" -o "$work/stripped" && "$work/stripped"; then
  echo "[PASS] a linker that drops dead symbols keeps the data in use"
else
  echo "[FAIL] a linker that drops dead symbols keeps the data in use"
  fail=1
fi

libraries=(-pthread)
shapes=()
if [ "$(uname)" = Linux ]; then
  libraries+=(-latomic)
  "$host_cc" -dM -E -x c /dev/null | grep -q __clang__ && shapes=(-DHOST_LAYS_OUT_ODD_SIZES_ITS_OWN_WAY)
fi
for shared in "wide_atomics" "aligned_structs -DDEFINES_VARIADIC"; do
  read -r unit host_only <<<"$shared"
  source=test/objects/$unit.c
  ours=(-w ${shapes[@]+"${shapes[@]}"} -DSIDE=ours -DOTHER=theirs -DCHECKS_ALIGNMENT)
  "$host_cc" -w -O1 ${shapes[@]+"${shapes[@]}"} -DSIDE=theirs -DOTHER=ours $host_only -c "$source" -o "$work/theirs.o"
  "$host_cc" -w -O1 ${shapes[@]+"${shapes[@]}"} -c "$source" -o "$work/host_main.o"
  for level in 0 1 2; do
    if "$wcc" --target=native "-O$level" "${ours[@]}" -c "$source" -o "$work/ours.o" &&
       "$wcc" --target=native "-O$level" -w ${shapes[@]+"${shapes[@]}"} -c "$source" -o "$work/wcc_main.o" &&
       "$host_cc" "$work/host_main.o" "$work/ours.o" "$work/theirs.o" "${libraries[@]}" -o "$work/shared" &&
       "$work/shared" &&
       "$wcc" --target=native "-O$level" "${ours[@]}" "$source" "$work/wcc_main.o" "$work/theirs.o" -o "$work/shared" &&
       "$work/shared"; then
      echo "[PASS] $unit shared with the host compiler, -O$level"
    else
      echo "[FAIL] $unit shared with the host compiler, -O$level"
      fail=1
    fi
  done
done

for level in 0 1 2; do
  if "$wcc" --target=native "-O$level" test/objects/merged_frames.c -o "$work/merged_frames" && "$work/merged_frames"; then
    echo "[PASS] an inlined function's frame inside an over-aligned one, -O$level"
  else
    echo "[FAIL] an inlined function's frame inside an over-aligned one, -O$level"
    fail=1
  fi
done

if "$wcc" --target=native test/objects/overaligned_variadic.c -o "$work/overaligned" && "$work/overaligned"; then
  echo "[PASS] a variadic argument aligned to 32 bytes"
else
  echo "[FAIL] a variadic argument aligned to 32 bytes"
  fail=1
fi

if "$wcc" --target=native test/objects/zeros.c -o "$work/zeros" && "$work/zeros"; then
  echo "[PASS] only zero data"
else
  echo "[FAIL] only zero data"
  fail=1
fi

echo 'int add(int a, int b) { return a + b; } int main(void) { return add(20, 22); }' >"$work/module.c"
if "$wcc" --target=native --emit-njvm "$work/module.c" -o "$work/module.nir" &&
   "$(dirname "$wcc")/wcc-aot" -c "$work/module.o" <"$work/module.nir"; then
  echo "[PASS] an object of a module written out"
else
  echo "[FAIL] an object of a module written out"
  fail=1
fi

if [ "$(uname -sm)" = 'Linux x86_64' ]; then
  for level in 0 1 2; do
    if "$wcc" --target=native "-O$level" test/objects/stack_structs.c -o "$work/stack_structs" && "$work/stack_structs"; then
      echo "[PASS] a tail call passes structs in the stack its caller received, -O$level"
    else
      echo "[FAIL] a tail call passes structs in the stack its caller received, -O$level: case $?"
      fail=1
    fi
  done
elif "$wcc" --target=native -c test/objects/stack_structs.c -o "$work/stack_structs.o" 2>/dev/null; then
  echo "[FAIL] accepted: a tail call passing a pointer to its caller's copy of a struct"
  fail=1
else
  echo "[PASS] refused: a tail call passing a pointer to its caller's copy of a struct"
fi

for refused in 'int f(int n, ...) { return n; }' \
               'static int f(int n, ...) { return n; } int (*g)(int, ...) = f;' \
               'int f(void) { int x; __asm__("mov %0, #1" : "=r"(x)); return x; }' \
               'int g(int); long f(int n) { __attribute__((musttail)) return g(n); }' \
               'int g(int); int f(int n) { __attribute__((musttail)) return g(n) + 1; }' \
               'int g(int, ...); int f(int n) { __attribute__((musttail)) return g(n, n); }' \
               'int g(int); int f(int n) { __attribute__((musttail)) g(n); return 0; }' \
               'int g(int) __attribute__((musttail));' \
               'typedef struct { long f[3]; } S; int g(S); int f(int n) { S s = {{n}}; __attribute__((musttail)) return g(s); }' \
               '__attribute__((constructor)) void f(void) {}'; do
  echo "$refused" >"$work/refused.c"
  if "$wcc" --target=native -c "$work/refused.c" -o "$work/refused.o" 2>/dev/null; then
    echo "[FAIL] accepted: $refused"
    fail=1
  else
    echo "[PASS] refused: $refused"
  fi
done
exit $fail
