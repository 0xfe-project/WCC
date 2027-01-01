#!/bin/bash
set -u

. "$(dirname "$0")/prerequisites.sh"
. "$test_dir/vendor-chibicc.sh"
require_vendor_chibicc
build_wcc
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/vendor"
build_vendor_chibicc "$work/vendor"
cd "$root/vendor/chibicc" || exit 1

pass=0
fail=0
for src in test/*.c; do
  name=$(basename "$src")
  if "$work/vendor/chibicc" -E "${vendor_include_flags[@]}" "$src" >"$work/expected" 2>"$work/err" &&
     "$wcc" --target=linux-x86_64 -E "${vendor_include_flags[@]}" "$src" >"$work/actual" 2>"$work/err" &&
     cmp -s "$work/expected" "$work/actual"; then
    echo "[PASS] $name"
    pass=$((pass + 1))
  else
    echo "[FAIL] $name"
    head -3 "$work/err"
    diff -u "$work/expected" "$work/actual" | head -20
    fail=$((fail + 1))
  fi
done

echo
echo "preprocess: $pass passed, $fail failed"
[ $fail -eq 0 ]
