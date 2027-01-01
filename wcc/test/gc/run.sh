#!/bin/bash
set -u

here=$(cd "$(dirname "$0")" && pwd)
. "$here/../prerequisites.sh"
build_wcc
require_njvm_runner
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

if [ "$#" -gt 0 ]; then
    cases="$*"
else
    cases=""
    for src in "$here"/*.c; do cases="$cases $(basename "$src" .c)"; done
fi

pass=0
fail=0
for name in $cases; do
    src="$here/$name.c"
    if [[ "$name" == roots-thread || "$name" == thread-* ]]; then
        libc_srcs=$(cd "$libc" && find . -name '*.c' | LC_ALL=C sort | sed 's|^\./||' \
            | grep -v 'src/__init_tls.c' | grep -v 'src/malloc.c' \
            | grep -v 'src/crt1-command.c' | grep -v 'src/__main_void.c' \
            | sed "s|^|$libc/|")
        WNJR_CACHE=0 "$wcc" -DGC_TEST -D_REENTRANT --import-memory --shared-memory \
            -o "$work/$name.nir" "$src" "$here/../pthread/wasi_threads_stubs.c" $libc_srcs \
            >"$work/$name.compile" 2>&1
    else
        WNJR_CACHE=0 "$wcc" -DGC_TEST -o "$work/$name.nir" "$src" >"$work/$name.compile" 2>&1
    fi
    if [ "$?" -ne 0 ]; then
        echo "[FAIL] $name: compile"
        head -5 "$work/$name.compile"
        fail=$((fail + 1))
        continue
    fi
    echo main >"$work/$name.calls"
    NODE_NO_WARNINGS=1 within_seconds 60 node "$test_dir/njvm-run.mjs" "$work/$name.nir" --batch "$work/$name.calls" >"$work/$name.out" 2>"$work/$name.err"
    rc=$?
    if [ "$rc" -eq 0 ] && [ "$(tail -1 "$work/$name.out")" = "main -> 0" ]; then
        echo "[pass] $name"
        pass=$((pass + 1))
    else
        echo "[FAIL] $name: exit $rc"
        head -10 "$work/$name.out"
        head -5 "$work/$name.err"
        fail=$((fail + 1))
    fi
done

echo "gc: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
