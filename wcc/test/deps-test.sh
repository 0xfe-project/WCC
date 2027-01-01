#!/bin/bash

set -u

. "$(dirname "$0")/prerequisites.sh"
build_wcc

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

pass=0
fail=0

ok()  { pass=$((pass + 1)); echo "[PASS] $1"; }
bad() { fail=$((fail + 1)); echo "[FAIL] $1"; [ -n "${2:-}" ] && echo "       $2"; return 0; }

deps() { "$wcc" --deps "$1" > "$work/out" 2> "$work/err" || { cat "$work/err" >&2; return 1; }; }

real_of() { ( cd "$(dirname "$1")" && printf '%s/%s\n' "$(pwd)" "$(basename "$1")" ); }

cat > "$work/bare.c" <<'EOF'
int main(void) { return 0; }
EOF

if deps "$work/bare.c"; then
  lines=$(wc -l < "$work/out" | tr -d ' ')
  if [ "$lines" = 1 ] && [ "$(cat "$work/out")" = "$(real_of "$work/bare.c")" ]; then
    ok "bare unit: the list is the unit itself, once"
  else
    bad "bare unit: the list is the unit itself, once" "$(cat "$work/out")"
  fi
else
  bad "bare unit: --deps failed"
fi

cat > "$work/stdio.c" <<'EOF'
#include <stdio.h>
int main(void) { printf("hi\n"); return 0; }
EOF

if deps "$work/stdio.c"; then
  head -1 "$work/out" | grep -qx "$(real_of "$work/stdio.c")" \
    && ok "unit first" || bad "unit first" "$(head -1 "$work/out")"

  n=$(grep -c '/include/stdio\.h$' "$work/out")
  [ "$n" = 1 ] && ok "stdio.h once, not once per spelling" || bad "stdio.h once" "$n entries"
  n=$(grep -c '/include/musl-src/stdio\.h$' "$work/out")
  [ "$n" = 1 ] && ok "the musl-src wrapper once" || bad "the musl-src wrapper once" "$n entries"

  grep -q 'stdlib\.h$' "$work/out" \
    && bad "stdlib.h absent (stdio.h does not reach it)" "$(cat "$work/out")" \
    || ok "stdlib.h absent (stdio.h does not reach it)"
  grep -q 'math\.h$' "$work/out" \
    && bad "math.h absent" "$(cat "$work/out")" || ok "math.h absent"
else
  bad "stdio unit: --deps failed"
fi

cat > "$work/dead.c" <<'EOF'
#if 0
#include <math.h>
#endif
#ifdef NOT_DEFINED
#include <stdlib.h>
#endif
int main(void) { return 0; }
EOF

if deps "$work/dead.c"; then
  grep -q 'math\.h$' "$work/out" \
    && bad "#if 0 header absent" "$(cat "$work/out")" || ok "#if 0 header absent"
  grep -q 'stdlib\.h$' "$work/out" \
    && bad "undefined-ifdef header absent" "$(cat "$work/out")" \
    || ok "undefined-ifdef header absent"
else
  bad "dead branch unit: --deps failed"
fi

mkdir -p "$work/diamond"
cat > "$work/diamond/b.h" <<'EOF'
#ifndef B_H
#define B_H
typedef int b_t;
#endif
EOF
cat > "$work/diamond/a.h" <<'EOF'
#include "b.h"
EOF
cat > "$work/diamond/c.h" <<'EOF'
#include "b.h"
EOF
cat > "$work/diamond/diamond.c" <<'EOF'
#include "a.h"
#include "c.h"
int main(void) { return 0; }
EOF

if deps "$work/diamond/diamond.c"; then
  n=$(grep -c 'diamond/b\.h$' "$work/out")
  [ "$n" = 1 ] && ok "guarded header: listed once" || bad "guarded header: listed once" "$n entries"
  if grep -q 'diamond/a\.h$' "$work/out" && grep -q 'diamond/c\.h$' "$work/out"; then
    ok "user headers are dependencies"
  else
    bad "user headers are dependencies" "$(cat "$work/out")"
  fi
else
  bad "diamond unit: --deps failed"
fi

for unit in "$work/bare.c" "$work/stdio.c" "$work/dead.c" "$work/diamond/diamond.c"; do
  [ -f "$unit" ] || continue
  name=$(basename "$unit" .c)
  deps "$unit" || { bad "$name: --deps failed"; continue; }

  dup=$(sort "$work/out" | uniq -d)
  [ -z "$dup" ] && ok "$name: no repeats" || bad "$name: no repeats" "$dup"

  missing=""
  while IFS= read -r p; do
    case "$p" in
      /*) [ -e "$p" ] || missing="$p (missing)";;
      *)  [ -e "$root/$p" ] || missing="$p (missing)";;
    esac
  done < "$work/out"
  [ -z "$missing" ] && ok "$name: every entry resolves" \
                    || bad "$name: every entry resolves" "$missing"
done

echo
echo "Results: $pass passed, $fail failed"
exit $fail
