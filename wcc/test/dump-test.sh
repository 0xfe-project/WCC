#!/bin/bash
set -u

. "$(dirname "$0")/prerequisites.sh"
. "$test_dir/vendor-chibicc.sh"
require_vendor_chibicc
build_wcc
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

give_vendor_the_wcc_dumper() {
  cp "$root/wcc/dump.c" "$1/dump.c" &&
    echo '#include "chibicc.h"' >"$1/wcc.h" &&
    (cd "$1" && patch -s -p1 <"$test_dir/vendor-dump.patch")
}

without_data_liveness_which_chibicc_never_computes() {
  sed -E '/^global /s/ live( |$)/\1/' "$1"
}

mkdir "$work/vendor"
build_vendor_chibicc "$work/vendor" give_vendor_the_wcc_dumper
flags=(--dump-ast "${vendor_include_flags[@]}")

if [ $# -gt 0 ]; then
  sources=()
  for src in "$@"; do sources+=("$(cd "$(dirname "$src")" && pwd)/$(basename "$src")"); done
else
  sources=("$root"/vendor/chibicc/test/*.c "$test_dir"/cases/*.c)
fi
cd "$root/vendor/chibicc" || exit 1

pass=0
fail=0
for src in "${sources[@]}"; do
  name=$(basename "$src")
  "$work/vendor/chibicc" "${flags[@]}" "$src" >"$work/vendor.out" 2>"$work/vendor.err"; vendor_status=$?
  "$wcc" --target=linux-x86_64 "${flags[@]}" "$src" >"$work/wcc.out" 2>"$work/wcc.err"; wcc_status=$?
  without_data_liveness_which_chibicc_never_computes "$work/vendor.out" >"$work/expected"
  without_data_liveness_which_chibicc_never_computes "$work/wcc.out" >"$work/actual"
  if [ $vendor_status -eq 0 ] && [ $wcc_status -eq 0 ] && [ -s "$work/actual" ] &&
     cmp -s "$work/expected" "$work/actual"; then
    echo "[PASS] $name"
    pass=$((pass + 1))
  else
    echo "[FAIL] $name (vendor exit $vendor_status, wcc exit $wcc_status)"
    head -3 "$work/vendor.err" "$work/wcc.err"
    diff -u "$work/expected" "$work/actual" | head -20
    fail=$((fail + 1))
  fi
done

"$wcc" --target=linux-x86_64 "${flags[@]}" "$test_dir/cases/labelval.c" >"$work/labelval"
for kind in LABEL_VAL GOTO_EXPR; do
  if grep -q " $kind " "$work/labelval"; then
    echo "[PASS] labelval.c dumps $kind"
  else
    echo "[FAIL] labelval.c dump has no $kind node"
    fail=$((fail + 1))
  fi
done

echo
echo "dump: $pass agree with chibicc, $fail failed"
[ $fail -eq 0 ]
