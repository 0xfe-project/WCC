#!/bin/bash

set -u

. "$(dirname "$0")/prerequisites.sh"
work="$root/.bootstrap/emit"
tdir="$root/vendor/chibicc"
tests="$tdir/test"

cd "$root" || exit 1
. "$test_dir/libc-units.sh"
require_vendor_chibicc
build_wcc
require_njvm_runner
if [ ! -f .bootstrap/stage2.nir ]; then
  wcc/test/bootstrap.sh > /dev/null || { echo "FAIL: no self-built compiler"; exit 1; }
fi
mkdir -p "$work" || exit 1

guest() { # $1 = file for stdout; the rest = the compiler's words
  local out=$1
  shift
  local words=(--guest-arg ./wcc/wcc)
  local w
  for w in "$@"; do words+=(--guest-arg "$w"); done
  njvm_run .bootstrap/stage2.nir "${words[@]}" bootstrap_main > "$out" 2> "$out.err"
  local rc=$?
  if [ "$(tail -1 "$out")" = 0 ]; then
    sed -e '$d' "$out" > "$out.trim"
    mv "$out.trim" "$out"
  fi
  return $rc
}

echo "[NOT RUN] macro: it prints the time of its own compilation"
cases=$(cd "$tests" && ls *.c | sed 's/\.c$//' | grep -vx macro)

pass=0
fail=0
failed=""

target=--target=linux-x86_64
for mode in -E --dump-ast; do
  tag=${mode#--}
  tag=${tag#-}
  for name in $cases; do
    host="$work/host.$name.$tag"
    gst="$work/guest.$name.$tag"
    ./wcc/wcc "$mode" $target -Ivendor/chibicc -Ivendor/chibicc/test "vendor/chibicc/test/$name.c" > "$host" 2>&1
    if ! guest "$gst" "$mode" $target -Ivendor/chibicc -Ivendor/chibicc/test "vendor/chibicc/test/$name.c"; then
      echo "[FAIL] $name $mode: the self-built compiler exited nonzero"
      head -2 "$gst.err" | sed "s/^/        /"
      fail=$((fail + 1)); failed="$failed $name/$mode"; continue
    fi
    if cmp -s "$host" "$gst"; then
      pass=$((pass + 1))
    else
      echo "[FAIL] $name $mode: the two compilers disagree"
      diff "$host" "$gst" | head -6 | sed "s/^/        /"
      fail=$((fail + 1)); failed="$failed $name/$mode"
    fi
  done
done

libc_units wcc-libc
for name in arith initializer control; do
  host="$work/$name.host.nir"
  gst=".bootstrap/emit/$name.guest.nir"
  rm -f "$gst"
  if ! ./wcc/wcc -o "$host" $units "vendor/chibicc/test/$name.c" vendor/chibicc/test/common; then
    echo "[FAIL] $name: the host compiler rejected the case"
    fail=$((fail + 1)); failed="$failed $name/module"; continue
  fi
  if ! guest "$work/$name.guest.log" -o "$gst" $units "vendor/chibicc/test/$name.c" vendor/chibicc/test/common; then
    echo "[FAIL] $name: the self-built compiler exited nonzero"
    fail=$((fail + 1)); failed="$failed $name/module"; continue
  fi
  if cmp -s "$host" "$gst"; then
    pass=$((pass + 1))
  else
    echo "[FAIL] $name: the emitted modules differ"
    fail=$((fail + 1)); failed="$failed $name/module"
  fi
done

echo
echo "bootstrap-emit: $pass identical, $fail differ"
[ -n "$failed" ] && echo "failed:$failed"
[ $fail -eq 0 ]
