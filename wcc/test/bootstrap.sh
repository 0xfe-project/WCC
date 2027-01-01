#!/bin/bash

set -u

. "$(dirname "$0")/prerequisites.sh"
work="$root/.bootstrap"

cd "$root" || exit 1
. wcc/test/libc-units.sh
build_wcc
require_njvm_runner

libc_units wcc-libc
srcs="$units $(echo wcc/*.c) wcc/test/self-entry.c"

rm -rf "$work"
mkdir -p "$work" || exit 1

compile_on_wnjr() { # $1 module to run, $2 module to write, both as the guest sees them
  local args=(--guest-arg ./wcc/wcc --guest-arg -o --guest-arg "$2")
  for a in $srcs; do args+=(--guest-arg "$a"); done
  njvm_run "$1" "${args[@]}" bootstrap_main > /dev/null
}

echo "sources: $(echo $srcs | wc -w | tr -d ' ') files"

echo "stage1: wcc builds the compiler"
if ! ./wcc/wcc -o "$work/stage1.nir" $srcs 2> "$work/stage1.log"; then
  sed "s|$root/||g" "$work/stage1.log" | head -20
  echo "FAIL: the host compiler cannot build it"
  exit 1
fi
echo "       $(wc -c < "$work/stage1.nir" | tr -d ' ') bytes"

echo "stage2: that module, on WNJR, builds it again"
if ! compile_on_wnjr .bootstrap/stage1.nir .bootstrap/stage2.nir 2> "$work/stage2.log"; then
  head -20 "$work/stage2.log"
  echo "FAIL: the module built by wcc did not run on WNJR"
  exit 1
fi
echo "       $(wc -c < "$work/stage2.nir" | tr -d ' ') bytes"

echo "stage3: stage2, on WNJR, builds it a third time"
if ! compile_on_wnjr .bootstrap/stage2.nir .bootstrap/stage3.nir 2> "$work/stage3.log"; then
  head -20 "$work/stage3.log"
  echo "FAIL: stage2 did not run on WNJR"
  exit 1
fi
echo "       $(wc -c < "$work/stage3.nir" | tr -d ' ') bytes"

fail=0
if cmp -s "$work/stage1.nir" "$work/stage2.nir"; then
  echo "stage1 == stage2: the compiler built by itself emits the same bytes"
else
  echo "FAIL: stage1 and stage2 differ ($(cmp "$work/stage1.nir" "$work/stage2.nir" 2>&1))"
  fail=1
fi
if cmp -s "$work/stage2.nir" "$work/stage3.nir"; then
  echo "stage2 == stage3: fixed point"
else
  echo "FAIL: stage2 and stage3 differ ($(cmp "$work/stage2.nir" "$work/stage3.nir" 2>&1))"
  fail=1
fi
[ $fail -eq 0 ] && echo "bootstrap: ok"
exit $fail
