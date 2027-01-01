#!/usr/bin/env bash
set -uo pipefail
export LC_ALL=C
cd "$(dirname "$0")/.."
first=${1:-1}
last=${2:-50}
wcc=${WCC:-./wcc}
host_cc=${CC:-$(command -v clang || echo cc)}
work=${KEEP:-$(mktemp -d)}
[ -n "${KEEP:-}" ] || trap 'rm -rf "$work"' EXIT
fail=0

for seed in $(seq "$first" "$last"); do
  src="$work/$seed.c"
  python3 test/fuzz/generate.py "$seed" >"$src"
  "$host_cc" -std=gnu11 -w -O1 -ffp-contract=off "$src" -o "$work/$seed.host" || exit 2
  "$work/$seed.host" >"$work/$seed.expected"
  for level in 0 1 2; do
    if ! "$wcc" --target=native "-O$level" "$src" -o "$work/$seed.$level" 2>"$work/$seed.log"; then
      echo "[FAIL] seed $seed -O$level: does not compile: $(tail -1 "$work/$seed.log")"
      fail=1
      continue
    fi
    "$work/$seed.$level" >"$work/$seed.out" 2>/dev/null
    if ! cmp -s "$work/$seed.expected" "$work/$seed.out"; then
      echo "[FAIL] seed $seed -O$level: $(diff "$work/$seed.expected" "$work/$seed.out" | sed -n 2p)"
      fail=1
    fi
  done
  rm -f "$work/$seed".host "$work/$seed".[012] "$work/$seed".expected "$work/$seed".out
done
[ $fail = 0 ] && echo "[PASS] seeds $first-$last"
exit $fail
