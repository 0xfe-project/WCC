#!/bin/bash
set -u

usage() { echo "usage: chibicc-test.sh [--target=native|wasm] [case...]"; exit 2; }

target=native
case "${1:-}" in
  --target=native|--target=wasm) target=${1#--target=}; shift ;;
  -*) usage ;;
esac

. "$(dirname "$0")/prerequisites.sh"
. "$test_dir/libc-units.sh"
require_vendor_chibicc
build_wcc
host_cc=${CC:-cc}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$root/vendor/chibicc" || exit 1

levels="0 1 2"
data_model_values=
if [ $target = wasm ]; then
  require_njvm_runner
  libc_units "$libc"
  levels=default
  data_model_values="$test_dir/chibicc-ilp32.txt"
elif echo '_Static_assert(sizeof(long double) == 8, "");' | "$host_cc" -xc -fsyntax-only - 2>/dev/null; then
  data_model_values="$work/long-double-is-double"
  grep -E '^sizeof\((long double|5\.l|2\.0L)\)' "$test_dir/chibicc-ilp32.txt" >"$data_model_values"
fi

recording_assert='void assert(int expected, int actual, char *code) { printf("%s\t%d\t%d\n", code, expected, actual); }'
{
  echo '#include "test.h"'
  sed -e '/^#include <stdio.h>/d' -e '/^#include <stdlib.h>/d' -e 's/^void assert(/static void exiting_assert(/' test/common
  printf '%s\n' "$recording_assert"
} >"$work/common.c"

build_native() { "$wcc" --target=native "-O$2" -Itest "test/$1.c" "$work/common.c" -o "$work/case"; }
run_native() { "$work/case"; }

build_wasm() {
  local threads=
  case "$1" in atomic|tls)
    threads="-D_REENTRANT --import-memory --shared-memory -I$libc/src $test_dir/pthread/wasi_threads_stubs.c $libc/src/pthread_create.c" ;;
  esac
  "$wcc" --target=wasm -Itest $threads -o "$work/case.nir" $units "$work/common.c" "test/$1.c"
}
run_wasm() {
  echo main >"$work/calls"
  njvm_run "$work/case.nir" --batch "$work/calls" | sed '/^main -> 0$/d'
  return "${PIPESTATUS[0]}"
}

deliberate_refusal() {
  case "$1-$target" in
    asm-*) echo "this expression is not supported yet" ;;
    function-native)
      echo "the address of a variadic function defined here is unsupported"
      echo "a long double passed between wcc and other C code is unsupported on this target"
      ;;
    constexpr-wasm) echo "a constant shift past the width of its type" ;;
    *) return 1 ;;
  esac
}

known_deviations() {
  grep "^$1	" "$test_dir/chibicc-deviations.txt" | cut -f2-3
}

disagreements() {
  awk -F'\t' -v host="$1" -v data_model="$2" -v deviations="$work/deviations" '
    BEGIN {
      while ((getline line < deviations) > 0) { split(line, known, "\t"); deviates[known[1] FS known[2]] = 1 }
      while (data_model && (getline line < data_model) > 0) { split(line, known, "\t"); by_data_model[known[1] FS known[2]] = 1 }
    }
    {
      host_line = ""
      if (host && (getline host_line < host) <= 0) { print "the host ends before: " $0; next }
      if (NF == 3) {
        split(host_line, oracle, "\t")
        if ($2 == $3 || $0 == host_line || ($1 FS $3) in by_data_model) next
        if (($1 FS $3) in deviates || ($1 FS "any") in deviates) next
        printf "%s => %s, chibicc expects %s%s\n", $1, $3, $2, host ? ", the host gives " oracle[3] : ""
      } else if (host && $0 != host_line) print "the host prints " host_line ", not " $0
    }
    { last = $0 }
    END {
      if (host && (getline host_line < host) > 0) print "output ends before: " host_line
      if (!host && last != "OK") print "the last line is not OK"
    }
  ' "$3"
}

pass=0
fail=0
refused=0
[ $# -gt 0 ] || set -- $(cd test && ls *.c | sed 's/\.c$//')
for name in "$@"; do
  [ -f "test/$name.c" ] || { echo "[FAIL] $name: no such case"; fail=$((fail + 1)); continue; }
  known_deviations "$name" >"$work/deviations"
  oracle=
  if "$host_cc" -w -std=gnu11 -pthread -fcommon -Dalloca=__builtin_alloca -Itest "test/$name.c" "$work/common.c" -o "$work/host" 2>/dev/null; then
    oracle="$work/host.out"
    "$work/host" >"$oracle"
  fi
  for level in $levels; do
    label="$name ($target -O$level)"
    if ! build_$target "$name" "$level" >"$work/log" 2>&1; then
      if refusals=$(deliberate_refusal "$name") && refusal=$(grep -oF -m1 "$refusals" "$work/log"); then
        echo "[REFUSED] $label: $refusal"
        refused=$((refused + 1))
      else
        echo "[FAIL] $label: does not compile"
        tail -2 "$work/log" | sed 's/^/        /'
        fail=$((fail + 1))
      fi
      continue
    fi
    run_$target >"$work/out" 2>"$work/err"
    status=$?
    disagreements "$oracle" "$data_model_values" "$work/out" >"$work/disagreements"
    if [ $status -eq 0 ] && [ -s "$work/out" ] && [ ! -s "$work/disagreements" ]; then
      echo "[PASS] $label"
      pass=$((pass + 1))
    else
      echo "[FAIL] $label: exit $status"
      head -20 "$work/disagreements" | sed 's/^/        /'
      head -3 "$work/err" | sed 's/^/        /'
      fail=$((fail + 1))
    fi
  done
done

echo
echo "chibicc ($target): $pass passed, $fail failed, $refused refused by design"
[ $fail -eq 0 ]
