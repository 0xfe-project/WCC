#!/bin/bash

set -u

. "$(dirname "$0")/prerequisites.sh"

wasm=${WCC_WASM:-}
wasmtime=${WASMTIME:-wasmtime}

[ -f "$wasm" ] || not_run "WCC_WASM does not name a wcc.wasm"
command -v "$wasmtime" >/dev/null || not_run "$wasmtime is not installed"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

pass=0; fail=0
ok()  { pass=$((pass+1)); echo "[pass] $1"; }
bad() { fail=$((fail+1)); echo "[FAIL] $1"; }
count() { find "$1/.wcc-cache" -name '*.pp' 2>/dev/null | wc -l; }
keys() {
  (cd "$1" && find .wcc-cache -type f -printf '%f %T@\n' 2>/dev/null | sort)
}

mkdir -p "$work/main" || exit 1
cp "$wasm" "$work/main/wcc.wasm"
cp "$wasm" "$work/outside.wasm"
cat > "$work/main/main.c" <<'EOF'
#include <stdio.h>
int main(void) { puts("wasi-cache"); return 0; }
EOF

(
  cd "$work/main" || exit 1
  "$wasmtime" run --dir . wcc.wasm -o cold.nir main.c &&
  "$wasmtime" run --dir . wcc.wasm -o warm.nir main.c
) > "$work/main/build.log" 2>&1 || {
  bad "the default cache build failed"; head -5 "$work/main/build.log"; exit 1;
}

n=$(count "$work/main")
if [ "$n" -gt 0 ] && cmp -s "$work/main/cold.nir" "$work/main/warm.nir"; then
  ok "the default .wcc-cache is used and a hit emits the same module"
else
  bad "the default cache did not hit, or its output differs ($n entries)"
fi

keys "$work/main" > "$work/keys.before"
(
  cd "$work/main" && "$wasmtime" run --dir . wcc.wasm -o warm2.nir main.c
) > "$work/main/warm2.log" 2>&1
keys "$work/main" > "$work/keys.after"
if cmp -s "$work/keys.before" "$work/keys.after" && [ "$(count "$work/main")" -eq "$n" ]; then
  ok "a warm run reads entries without rewriting them"
else
  bad "a warm run rewrote or added entries"
fi

cp "$work/main/wcc.wasm" "$work/main/changed.wasm"
printf '\000\002\001x' >> "$work/main/changed.wasm"
(
  cd "$work/main" &&
  "$wasmtime" run --dir . changed.wasm -o changed.nir main.c &&
  "$wasmtime" run --dir . changed.wasm -o changed-warm.nir main.c
) > "$work/main/changed.log" 2>&1 || {
  bad "the modified compiler failed"; head -5 "$work/main/changed.log"; exit 1;
}
if [ "$(count "$work/main")" -eq $((2*n)) ] &&
   cmp -s "$work/main/cold.nir" "$work/main/changed.nir" &&
   cmp -s "$work/main/cold.nir" "$work/main/changed-warm.nir"; then
  ok "a changed compiler has a disjoint cache and a warm hit"
else
  bad "a changed compiler reused old entries or changed its output"
fi

mkdir "$work/no-self"
cp "$work/main/main.c" "$work/no-self/main.c"
(
  cd "$work/no-self" &&
  "$wasmtime" run --dir . ../outside.wasm main.c
) > "$work/no-self/build.log" 2>&1 || {
  bad "an unreadable argv[0] made compilation fail"; head -5 "$work/no-self/build.log"; exit 1;
}
if [ "$(count "$work/no-self")" -eq 0 ] &&
   cmp -s "$work/main/cold.nir" "$work/no-self/main.nir"; then
  ok "an unreadable compiler image disables caching safely"
else
  bad "an unreadable compiler image used the cache or changed the output"
fi

mkdir "$work/bad-cache"
cp "$wasm" "$work/bad-cache/wcc.wasm"
cp "$work/main/main.c" "$work/bad-cache/main.c"
: > "$work/bad-cache/.wcc-cache"
(
  cd "$work/bad-cache" && "$wasmtime" run --dir . wcc.wasm main.c
) > "$work/bad-cache/build.log" 2>&1 || {
  bad "an unusable cache directory made compilation fail"; head -5 "$work/bad-cache/build.log"; exit 1;
}
if cmp -s "$work/main/cold.nir" "$work/bad-cache/main.nir"; then
  ok "an unusable cache directory does not prevent compilation"
else
  bad "an unusable cache directory changed the output"
fi

echo "cache-wasi: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
