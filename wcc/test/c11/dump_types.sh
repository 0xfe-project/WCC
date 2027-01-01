#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

echo 'unsigned __int128 wide; long long narrow;' >"$work/types.c"
"${WCC:-./wcc}" --dump-ast "$work/types.c" >"$work/types.ast"
for declaration in 'wide.*uint128' 'narrow.*long'; do
  grep -q "$declaration" "$work/types.ast" || { echo "[FAIL] dump_types: no $declaration"; cat "$work/types.ast"; exit 1; }
done
echo "[PASS] dump_types"
