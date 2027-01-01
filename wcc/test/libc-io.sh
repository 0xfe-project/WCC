#!/bin/bash

set -u

. "$(dirname "$0")/prerequisites.sh"
build_wcc
require_njvm_runner
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

. "$test_dir/libc-units.sh"
libc_units "$libc"

python3 - "$work/probe-data.txt" <<'EOF'
import sys
open(sys.argv[1], 'wb').write(b'x' * 1234)
EOF
mkdir -p "$work/probe-dir"

cases=""
if [ $# -gt 0 ]; then
  for c in "$@"; do cases="$cases $c"; done
else
  for src in "$test_dir"/libc-io/*.c; do cases="$cases $(basename "$src" .c)"; done
fi

pass=0; fail=0; failed=""
for name in $cases; do
  src="$test_dir/libc-io/$name.c"
  want="$test_dir/libc-io/$name.expect"
  if [ ! -f "$src" ]; then echo "[FAIL] $name: no such probe"; fail=$((fail+1)); failed="$failed $name"; continue; fi
  if [ ! -f "$want" ]; then echo "[FAIL] $name: no $name.expect"; fail=$((fail+1)); failed="$failed $name"; continue; fi
  if ! "$wcc" -o "$work/$name.nir" $units "$src" > "$work/$name.compile" 2>&1; then
    echo "[FAIL] $name: wcc rejected the probe"
    sed -e "s|$libc/||g" -e "s|$root/||g" "$work/$name.compile" | head -3 | sed "s/^/        /"
    fail=$((fail+1)); failed="$failed $name"; continue
  fi
  echo main > "$work/$name.calls"
  ( cd "$work" && njvm_run "$work/$name.nir" --batch "$work/$name.calls" ) \
    > "$work/$name.out" 2> "$work/$name.err"
  rc=$?
  if tail -1 "$work/$name.out" | grep -q "^main -> "; then
    sed -e "$ d" "$work/$name.out" > "$work/$name.guest"
  else
    cp "$work/$name.out" "$work/$name.guest"
  fi
  if [ $rc -ne 0 ]; then
    echo "[FAIL] $name: exit $rc"
    head -3 "$work/$name.err" | sed "s/^/        /"
    fail=$((fail+1)); failed="$failed $name"; continue
  fi
  if diff -u "$want" "$work/$name.guest" > "$work/$name.diff"; then
    pass=$((pass+1)); echo "[pass] $name"
  else
    echo "[FAIL] $name: output differs from $name.expect"
    sed "s/^/        /" "$work/$name.diff" | head -20
    fail=$((fail+1)); failed="$failed $name"
  fi
done

echo
echo "libc-io: $pass passed, $fail failed"
[ -n "$failed" ] && echo "failed:$failed"
[ $fail -eq 0 ]
