#!/bin/bash

set -u

. "$(dirname "$0")/prerequisites.sh"
build_wcc
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export XDG_CACHE_HOME="$work/cache"
cache="$XDG_CACHE_HOME/wcc"

pass=0; fail=0
ok()   { pass=$((pass+1)); echo "[pass] $1"; }
bad()  { fail=$((fail+1)); echo "[FAIL] $1"; }

run_case() {
  name=$1; src=$2; shift 2
  dir="$work/$name"
  mkdir -p "$dir" && rm -rf "$cache"
  ( cd "$dir" && cp "$src" main.c && "$wcc" "$@" -o cold.nir main.c ) > "$dir/cold.log" 2>&1     || { bad "$name: the cold build failed"; sed 's/^/        /' "$dir/cold.log" | head -3; return; }
  ( cd "$dir" && "$wcc" "$@" -o warm.nir main.c ) > "$dir/warm.log" 2>&1     || { bad "$name: the warm build failed"; sed 's/^/        /' "$dir/warm.log" | head -3; return; }
  if cmp -s "$dir/cold.nir" "$dir/warm.nir"; then
    ok "$name: a hit builds the same module a cold run does"
  else
    bad "$name: a hit built a different module ($(wc -c <"$dir/cold.nir") vs $(wc -c <"$dir/warm.nir") bytes)"
  fi
}

mkdir -p "$work/src"
cat > "$work/src/literals.c" <<'EOF'
#include <stdio.h>
#include <string.h>
static const char names[] = "alnum\0" "alpha\0" "blank\0" "xdigit";
int main(void) {
  int n = 0;
  for (const char *p = names; *p; p += strlen(p) + 1)
    n++;
  printf("%zu %d %s\n", sizeof(names), n, names + 20);
  return 0;
}
EOF
run_case literals "$work/src/literals.c"

cat > "$work/src/define.c" <<'EOF'
#include <stdio.h>
#ifndef SCALE
#error "SCALE must be defined"
#endif
int main(void) { printf("%d\n", SCALE * 3); return 0; }
EOF
dir="$work/define"
mkdir -p "$dir" && rm -rf "$cache"
( cd "$dir" && cp "$work/src/define.c" main.c   && "$wcc" -DSCALE=2 -o a.nir main.c && "$wcc" -DSCALE=7 -o b.nir main.c ) > "$dir/log" 2>&1   || { bad "define: the build failed"; sed 's/^/        /' "$dir/log" | head -3; }
if [ -s "$dir/a.nir" ] && [ -s "$dir/b.nir" ]; then
  if cmp -s "$dir/a.nir" "$dir/b.nir"; then
    bad "define: -DSCALE=2 and -DSCALE=7 shared one cache entry"
  else
    ok "define: a different -D takes a different entry"
  fi
fi

dir="$work/header"
mkdir -p "$dir" && rm -rf "$cache"
cat > "$dir/config.h" <<'EOF'
#define GREETING "first"
EOF
cat > "$dir/main.c" <<'EOF'
#include <stdio.h>
#include "config.h"
int main(void) { printf("%s\\n", GREETING); return 0; }
EOF
( cd "$dir" && "$wcc" -o before.nir main.c ) > "$dir/log" 2>&1   || { bad "header: the first build failed"; sed 's/^/        /' "$dir/log" | head -3; }
printf '#define GREETING "second"
' > "$dir/config.h"
( cd "$dir" && "$wcc" -o after.nir main.c ) > "$dir/log2" 2>&1   || { bad "header: the second build failed"; sed 's/^/        /' "$dir/log2" | head -3; }
if [ -s "$dir/before.nir" ] && [ -s "$dir/after.nir" ]; then
  if cmp -s "$dir/before.nir" "$dir/after.nir"; then
    bad "header: an edited header did not invalidate the entry"
  else
    ok "header: an edited header takes a new entry"
  fi
fi

echo "cache: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
