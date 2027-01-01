#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
host_cc=${CC:-$(command -v clang || echo cc)}
fail=0

for src in ${1:-test/c11/*.c}; do
  name=$(basename "$src" .c)
  if ! "$host_cc" -std=gnu11 -w -O1 "$src" -o "$work/$name.host"; then
    echo "[FAIL] $name: $host_cc does not compile it"
    fail=1
    continue
  fi
  expected=0
  "$work/$name.host" >"$work/$name.expected" || expected=$?
  for level in 0 1 2; do
    if ! "${WCC:-./wcc}" --target=native "-O$level" "$src" -o "$work/$name.$level"; then
      echo "[FAIL] $name -O$level: does not compile"
      fail=1
      continue
    fi
    status=0
    "$work/$name.$level" >"$work/$name.out" || status=$?
    if ((status != expected)) || ! cmp -s "$work/$name.expected" "$work/$name.out"; then
      echo "[FAIL] $name -O$level: exit $status, expected $expected"
      diff "$work/$name.expected" "$work/$name.out" | head -20 || true
      fail=1
    else
      echo "[PASS] $name -O$level"
    fi
  done
done
exit $fail
