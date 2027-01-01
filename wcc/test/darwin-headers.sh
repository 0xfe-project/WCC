#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
cd "$(dirname "$0")/.."
if [[ $(uname -s) != Darwin ]]; then
  echo "NOT RUN: macOS headers are compared with the macOS SDK, which $(uname -s) does not have"
  exit 77
fi
wcc=$PWD/${WCC:-wcc}
host_cc=${CC:-cc}
suite=$PWD/test/darwin-headers
arch=$(uname -m)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
fail=0

same() {
  if cmp -s "$2" "$3"; then
    echo "[PASS] $1"
  else
    echo "[FAIL] $1"
    diff "$2" "$3" | head -20 || true
    fail=1
  fi
}

python3 ../tools/scripts/gen_libc_embed.py --check
echo "[PASS] embedded tables match the files on disk"

python3 "$suite/generate.py" "$work" "$arch"
cd "$work"

for header in $(cd "$suite/../../include/sys/darwin-arm64" && find . -name '*.h' | sed 's,^\./,,' | sort); do
  printf '#include <%s>\nint main(void) { return 0; }\n' "$header" >alone.c
  if ! "$wcc" --target=native --dump-ast alone.c >/dev/null 2>alone.log; then
    echo "[FAIL] $header does not stand alone"
    head -3 alone.log
    fail=1
  fi
done

if "$host_cc" -w -std=gnu11 -fno-builtin -fsyntax-only prototypes.c 2>prototypes.log; then
  echo "[PASS] prototypes agree with the SDK"
else
  echo "[FAIL] prototypes disagree with the SDK"
  grep -A2 'error:' prototypes.log | head -20
  fail=1
fi

"$host_cc" -w layout.c -o layout.host
"$wcc" --target=native layout.c -o layout.wcc
./layout.host >layout.expected
./layout.wcc >layout.actual
same "values and layouts" layout.expected layout.actual

"$host_cc" -w -c symbols.c -o symbols.host.o
"$wcc" --target=native -c symbols.c -o symbols.wcc.o
xcrun nm -u symbols.host.o | sort >symbols.expected
xcrun nm -u symbols.wcc.o | sort >symbols.actual
same "symbols" symbols.expected symbols.actual
"$wcc" --target=native symbols.c -liconv -o symbols

cp "$wcc" detached-wcc
cp "$(dirname "$wcc")/wcc-aot" "$(dirname "$wcc")/libaot_rt.a" .
./detached-wcc --target=native layout.c -o detached
./detached >detached.actual
same "headers embedded in the compiler" layout.expected detached.actual

for source in "$suite"/*.c "$suite"/../../bench/*.c; do
  name=$(basename "$source" .c)
  "$host_cc" -std=gnu11 -w -O1 "$source" -o "$name.host"
  "./$name.host" >"$name.expected" 2>&1
  echo "exit 0" >>"$name.expected"
  for level in 0 1 2; do
    "$wcc" --target=native "-O$level" "$source" -o "$name.$level"
    status=0
    "./$name.$level" >"$name.actual" 2>&1 || status=$?
    echo "exit $status" >>"$name.actual"
    same "$name -O$level" "$name.expected" "$name.actual"
  done
done
exit $fail
