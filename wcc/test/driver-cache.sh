#!/usr/bin/env bash
set -uo pipefail
export LC_ALL=C
wcc=$(cd "$(dirname "${WCC:-$(dirname "$0")/../wcc}")" && pwd)/wcc
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export XDG_CACHE_HOME="$work/cache"
unset WNJR_CACHE
fail=0

pass() { echo "[PASS] $1"; }
flunk() { echo "[FAIL] $1"; fail=1; }

past=202001010000
settle() { find "$1" -type f -exec touch -t $past {} +; sleep 0.05; }

fresh_module() { WNJR_CACHE=0 "$wcc" "$@"; }

same_as_uncached() {
  local name=$1 module=$2
  shift 2
  if "$wcc" "$@" -o "$module" && fresh_module "$@" -o "$module.fresh" && cmp -s "$module" "$module.fresh"; then
    pass "$name"
  else
    flunk "$name"
  fi
}

entries() { find "$XDG_CACHE_HOME" -name '*.pp' 2>/dev/null | wc -l | tr -d ' '; }

cd "$work" || exit 2
echo 'int value(void) { return N; }' >flags.c
settle .
"$wcc" -DN=1 flags.c -o flags.nir
if [ "$(entries)" -gt 0 ]; then pass "a compilation leaves an entry"; else flunk "a compilation leaves an entry"; fi
before=$(entries)
"$wcc" -DN=1 flags.c -o flags.nir
if [ "$(entries)" = "$before" ]; then pass "the same compilation reuses its entry"; else flunk "the same compilation reuses its entry"; fi
same_as_uncached "another macro value has its own entry" flags.nir -DN=2 flags.c

printf 'int f(void) {\n#ifdef B\nreturn B;\n#else\nreturn 0;\n#endif\n}\n' >split.c
settle .
"$wcc" '-DA=1;D:B' split.c -o split.nir
same_as_uncached "a macro value cannot imitate another macro" split.nir -DA=1 -DB split.c

mkdir -p ab c a bc
echo '#define V 1' >ab/v.h
echo '#define V 2' >a/v.h
printf '#include "v.h"\nint v = V;\nint f(void) { return v; }\n' >paths.c
settle .
"$wcc" -Iab -Ic paths.c -o paths.nir
same_as_uncached "search paths keep their boundaries" paths.nir -Ia -Ibc paths.c

mkdir -p one two shared
echo 'int f(void) { return V; }' >body
for dir in one two; do (echo '#include "v.h"'; cat body) >$dir/unit.c; done
echo '#define V 1' >shared/v.h
echo '#define V 2' >two/v.h
settle .
"$wcc" -Ishared one/unit.c -o one.nir
same_as_uncached "equal sources in two directories have their own entries" two.nir -Ishared two/unit.c
(cd one && "$wcc" -I"$work/shared" unit.c -o unit.nir)
(cd two && same_as_uncached "equal names in two working directories see their own headers" unit.nir -I"$work/shared" unit.c; exit $fail) || fail=1

echo '#define V 3' >one/v.h
settle one
same_as_uncached "a header that appears earlier in the search is seen" one.nir -Ishared one/unit.c

printf '#include "h.h"\nint a(void) { return H; }\n' >first.c
printf '#include "h.h"\nint b(void) { return H; }\n' >second.c
echo '#define H 1' >h.h
settle .
"$wcc" first.c second.c -o both.nir
echo '#define H 2' >h.h
settle .
same_as_uncached "a header an earlier unit also read is a dependency" both.nir first.c second.c
same_as_uncached "an edit that keeps size and date is seen" both.nir second.c

echo 'const char *now(void) { return __TIME__; }' >clock.c
settle .
"$wcc" clock.c -o clock1.nir
sleep 1.1
"$wcc" clock.c -o clock2.nir
if cmp -s clock1.nir clock2.nir; then flunk "__TIME__ is not kept"; else pass "__TIME__ is not kept"; fi

echo 'int order(void) { return X; }' >order.c
if "$wcc" -UX -DX=7 order.c -o order.nir 2>/dev/null; then pass "-U before -D leaves the macro defined"; else flunk "-U before -D leaves the macro defined"; fi
if "$wcc" -DX=7 -UX order.c -o order.nir 2>/dev/null; then flunk "-U after -D removes the macro"; else pass "-U after -D removes the macro"; fi

for i in $(seq 200); do echo "int f$i(int x) { return x * $i + LONG_ENOUGH; }"; done >parallel.c
settle .
fresh_module -DLONG_ENOUGH=5 parallel.c -o expected.nir
bad=0
for round in 1 2 3 4 5; do
  rm -rf "$XDG_CACHE_HOME"
  jobs=()
  for i in 1 2 3 4 5 6; do "$wcc" -DLONG_ENOUGH=5 parallel.c -o parallel$i.nir & jobs+=($!); done
  for job in "${jobs[@]}"; do wait "$job" || bad=1; done
  for i in 1 2 3 4 5 6; do cmp -s expected.nir parallel$i.nir || bad=1; done
  "$wcc" -DLONG_ENOUGH=5 parallel.c -o parallel1.nir && cmp -s expected.nir parallel1.nir || bad=1
done
if [ $bad = 0 ] && [ -z "$(find "$XDG_CACHE_HOME" -name '*.tmp')" ]; then pass "parallel writers of one entry"; else flunk "parallel writers of one entry"; fi

exit $fail
