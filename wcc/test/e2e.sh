#!/bin/bash

set -u

. "$(dirname "$0")/prerequisites.sh"
build_wcc
require_njvm_runner
CC=${CC:-cc}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

if [ $# -gt 0 ]; then
  cases=""
  for c in "$@"; do cases="$cases $test_dir/e2e/$c.c"; done
else
  extra_units=""
  for u in $(cat "$test_dir"/e2e/*.units 2>/dev/null); do extra_units="$extra_units $u"; done
  cases=""
  for src in "$test_dir"/e2e/*.c; do
    base=$(basename "$src")
    skip=0
    for u in $extra_units; do
      [ "$u" = "$base" ] && skip=1
    done
    [ $skip -eq 1 ] || cases="$cases $src"
  done
fi

pass=0
fail=0
failed_cases=""

for src in $cases; do
  name=$(basename "$src" .c)
  calls="$test_dir/e2e/$name.calls"
  if [ ! -f "$calls" ]; then
    echo "[FAIL] $name: no $name.calls"
    fail=$((fail + 1))
    failed_cases="$failed_cases $name"
    continue
  fi

  srcs="$src"
  if [ -f "$test_dir/e2e/$name.units" ]; then
    for u in $(cat "$test_dir/e2e/$name.units"); do srcs="$srcs $test_dir/e2e/$u"; done
  fi

  msgpack="$work/$name.nir"
    flags=""
  [ -f "$test_dir/e2e/$name.flags" ] && flags=$(cat "$test_dir/e2e/$name.flags")
  if ! "$wcc" $flags -o "$msgpack" $srcs; then
    echo "[FAIL] $name: wcc rejected the source"
    fail=$((fail + 1))
    failed_cases="$failed_cases $name"
    continue
  fi

  expect="$test_dir/e2e/$name.expect"
  native_out="$work/$name-native.out"

  if [ -f "$expect" ]; then
    native_out="$expect"
  else
  decls="$work/$name-decls.c"
  body="$work/$name-body.c"
  labels="$work/$name-labels.txt"
  : > "$decls"
  : > "$body"
  : > "$labels"
  while IFS= read -r line; do
    case "$line" in ''|'#'*) continue ;; esac
    set -- $line
    fn=$1
    shift
    label="$fn"
    params=""
    call="$fn("
    first=1
    for a in "$@"; do
      label="$label $a"
      if [ -z "$params" ]; then params="int"; else params="$params, int"; fi
      if [ $first -eq 1 ]; then call="$call$a"; first=0; else call="$call, $a"; fi
    done
    call="$call)"
    [ -z "$params" ] && params="void"
    echo "int $fn($params);" >> "$decls"
    printf '%s\n' "  printf(\"$label -> %d\\n\", $call);" >> "$body"
    echo "$label" >> "$labels"
  done < "$calls"
  sort -u "$decls" -o "$decls"

  driver="$work/$name-driver.c"
  {
    echo '#include <stdio.h>'
    cat "$decls"
    echo 'int main(void) {'
    cat "$body"
    echo '  return 0;'
    echo '}'
  } > "$driver"

  if ! "$CC" -O1 -fcommon -o "$work/$name-native" $srcs "$driver" 2> "$work/$name-cc.log"; then
    echo "[FAIL] $name: the host compiler rejected the source"
    sed 's/^/        /' "$work/$name-cc.log"
    fail=$((fail + 1))
    failed_cases="$failed_cases $name"
    continue
  fi
  if ! "$work/$name-native" > "$work/$name-native.out"; then
    echo "[FAIL] $name: the host-compiled driver crashed"
    fail=$((fail + 1))
    failed_cases="$failed_cases $name"
    continue
  fi
  fi

  module_out="$work/$name-module.out"
  njvm_run "$msgpack" --batch "$calls" > "$module_out" 2> "$work/$name-run.err"
  code=$?
  if [ $code -ne 0 ]; then
    echo "[FAIL] $name: the module did not run"
    head -3 "$work/$name-run.err" | sed 's/^/        /'
    fail=$((fail + 1))
    failed_cases="$failed_cases $name"
    continue
  fi
  if diff -u "$native_out" "$module_out" > "$work/$name.diff"; then
    if [ -f "$expect" ]; then
      n=$(wc -l < "$expect" | tr -d ' ')
      echo "[PASS] $name: $n/$n results match $name.expect"
    else
      n=$(wc -l < "$labels" | tr -d ' ')
      echo "[PASS] $name: $n/$n calls agree with the host compiler"
    fi
    pass=$((pass + 1))
  else
    if [ -f "$expect" ]; then
      echo "[FAIL] $name: differs from $name.expect"
    else
      echo "[FAIL] $name: differs from the host compiler"
    fi
    sed 's/^/        /' "$work/$name.diff"
    fail=$((fail + 1))
    failed_cases="$failed_cases $name"
  fi
done

echo
if [ $fail -eq 0 ]; then
  echo "Results: $pass cases passed, 0 failed"
else
  echo "Results: $pass cases passed, $fail failed:$failed_cases"
  exit 1
fi
