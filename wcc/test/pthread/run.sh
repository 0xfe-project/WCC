#!/bin/bash
set -u

here=$(cd "$(dirname "$0")" && pwd)
. "$here/../prerequisites.sh"
. "$here/../libc-units.sh"
build_wcc
require_njvm_runner
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

libc_units "$libc"
units="$units $libc/src/pthread_create.c"

fail=0
for name in simple_thread multi_thread pthread_tests; do
  if ! "$wcc" -D_REENTRANT -I"$libc/src" --import-memory --shared-memory \
       -o "$work/$name.nir" "$here/wasi_threads_stubs.c" $units "$here/$name.c" 2>"$work/$name.err"; then
    echo "[FAIL] $name: compile"
    cat "$work/$name.err"
    fail=1
    continue
  fi
  while read -r function want; do
    grep -qw "$function" "$here/$name.c" || continue
    got=$(NODE_NO_WARNINGS=1 within_seconds 30 node "$test_dir/njvm-run.mjs" "$work/$name.nir" "$function" 2>"$work/$name.err")
    if [ "$got" = "$want" ]; then
      echo "[PASS] $function = $got"
    else
      echo "[FAIL] $function: want $want, got ${got:-nothing}"
      head -5 "$work/$name.err"
      fail=1
    fi
  done <"$here/expect.txt"
done
exit $fail
