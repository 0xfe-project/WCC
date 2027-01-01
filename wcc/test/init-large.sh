#!/bin/bash

set -u

. "$(dirname "$0")/prerequisites.sh"
build_wcc
require_njvm_runner
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

n=20000

awk -v n="$n" 'BEGIN {
  printf "int checksum(void) {\n  int t[%d] = {", n;
  for (i = 0; i < n; i++) printf "%s%d", (i ? "," : ""), i % 7;
  printf "};\n  unsigned s = 0;\n";
  printf "  for (int i = 0; i < %d; i++)\n    s = (s * 31 + (unsigned)t[i]) & 0xffff;\n", n;
  printf "  return (int)s;\n}\n";
}' > "$work/init.c"

awk -v n="$n" 'BEGIN {
  printf "int checksum(void) {\n  unsigned s = 0;\n";
  for (i = 0; i < n; i++) printf "  s = (s * 31 + %du) & 0xffffu;\n", i % 7;
  printf "  return (int)s;\n}\n";
}' > "$work/stmts.c"

want=$(awk -v n="$n" 'BEGIN { s = 0; for (i = 0; i < n; i++) s = (s * 31 + (i % 7)) % 65536; printf "%d", s }')

fail=0
for shape in init stmts; do
  ( ulimit -s 256; "$wcc" -o "$work/$shape.nir" "$work/$shape.c" ) 2> "$work/$shape.err"
  if [ $? -ne 0 ]; then
    echo "[FAIL] $shape: the compiler did not survive a 256 KB stack on $n elements"
    sed -n '1,5p' "$work/$shape.err"
    fail=1
    continue
  fi
  got=$(njvm_run "$work/$shape.nir" checksum 2>&1 | tail -1)
  if [ "$got" != "$want" ]; then
    echo "[FAIL] $shape: the checksum came back $got, want $want"
    fail=1
    continue
  fi
  echo "[pass] $shape: $n of them, a 256 KB stack, three wasm locals, checksum $got"
done

exit $fail
