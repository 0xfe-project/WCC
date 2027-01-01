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
statements() { tr -d '[:space:]' | tr ';' '\n'; }
mkdir "$work/host_cwd"
cp -Rp test "$work/host_cwd"
sed 's/^\(# [0-9]* "[^"]*"\) .*/\1/' test/line.c >"$work/host_cwd/test/line.c"
sed -e 's/< include4\.h$/<include4.h/' -e 's/^#include M13 >$/#include M13>/' test/macro.c >"$work/host_cwd/test/macro.c"
touch -r test/macro.c "$work/host_cwd/test/macro.c"
host_preprocess() {
  (cd "$work/host_cwd" && "${CC:-cc}" -E -P -w -std=gnu11 -nostdinc "${vendor_include_flags[@]}" "$1" 2>/dev/null)
}
agrees_with_an_oracle() {
  statements <"$work/expected" >"$work/chibicc"
  host_preprocess "$1" | statements >"$work/host"
  statements <"$work/actual" >"$work/wcc"
  awk -v chibicc="$work/chibicc" -v host="$work/host" '
    {
      theirs = hosts = ""
      if ((getline theirs < chibicc) <= 0) bad = 1
      getline hosts < host
      if ($0 != theirs && $0 != hosts) { print "wcc:     " $0; print "chibicc: " theirs; print "host:    " hosts; bad = 1 }
    }
    END { if ((getline theirs < chibicc) > 0) bad = 1; exit bad }
  ' "$work/wcc" >"$work/disagreements"
}

pass=0
fail=0
for src in test/*.c; do
  name=$(basename "$src")
  if "$work/vendor/chibicc" -E "${vendor_include_flags[@]}" "$src" >"$work/expected" 2>"$work/err" &&
     "$wcc" --target=linux-x86_64 -E "${vendor_include_flags[@]}" "$src" >"$work/actual" 2>"$work/err" &&
     agrees_with_an_oracle "$src"; then
    echo "[PASS] $name"
    pass=$((pass + 1))
  else
    echo "[FAIL] $name"
    head -3 "$work/err"
    head -20 "$work/disagreements"
    fail=$((fail + 1))
  fi
done

echo
echo "preprocess: $pass passed, $fail failed"
[ $fail -eq 0 ]
