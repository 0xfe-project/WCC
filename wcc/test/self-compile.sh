#!/bin/bash

set -u

mode=tus
run_cases=""
case "${1:-}" in
  --link) mode=link ;;
  --run) mode=run; shift; run_cases="${*:-}" ;;
  -*) echo "usage: self-compile.sh [--link | --run [case...]] [tu...]"; exit 2 ;;
  *) [ $# -gt 0 ] && mode=one ;;
esac

. "$(dirname "$0")/prerequisites.sh"
build_wcc
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$root" || exit 1

. "$test_dir/libc-units.sh"

tus=$(echo "$root"/wcc/*.c)

if [ "$mode" = link ]; then
  libc_units "$libc"
  if "$wcc" -o /dev/null $units $tus > "$work/link.log" 2>&1; then
    echo "link: ok"
    exit 0
  fi
  sed -e "s|$libc/||g" -e "s|$root/||g" "$work/link.log" | sort -u | head -60
  echo
  echo "link: $(sed -e "s|$libc/||g" -e "s|$root/||g" "$work/link.log" | sort -u | wc -l | tr -d ' ') distinct complaints"
  exit 1
fi

if [ "$mode" = run ]; then
  require_njvm_runner

  libc_units "$libc"

  scratch="$root/wcc/.self-run"
  rm -rf "$scratch"; mkdir -p "$scratch" || exit 1
  trap 'rm -rf "$scratch" "$work"' EXIT

  self="$work/wcc-self.nir"
  echo "building the self-compiler (this takes a while)"
  if ! "$wcc" -Dmain=__main_argc_argv -o "$self" $units \
        "$libc/src/crt1-command.c" "$libc/src/__main_void.c" "$root"/wcc/*.c; then
    echo "FAIL: the compiler could not build itself"
    exit 1
  fi

  if [ -n "$run_cases" ]; then
    names=""
    for c in $run_cases; do names="$names $(basename "$c" .c)"; done
  else
    names=$(for f in "$root"/wcc/test/e2e/*.c; do basename "$f" .c; done)
  fi

  same=0; differ=0; skipped=0; bad=""
  for name in $names; do
    rel="wcc/test/e2e/$name.c"
    src="$root/$rel"
    if [ ! -f "$src" ]; then
      echo "[FAIL] $name: no such case"; differ=$((differ+1)); bad="$bad $name"; continue
    fi
    if ! "$wcc" -o "$work/host-$name.nir" "$src" > "$work/host-$name.log" 2>&1; then
      skipped=$((skipped+1)); echo "[skip] $name: the host compiler rejects it"; continue
    fi
    if ! ( cd "$root" && njvm_run "$self" \
             --guest-arg wcc/wcc \
             --guest-arg -o --guest-arg "wcc/.self-run/$name.nir" \
             --guest-arg "$rel" _start ) > "$work/self-$name.log" 2>&1; then
      differ=$((differ+1)); bad="$bad $name"
      echo "[FAIL] $name: the self-compiler did not finish a run"
      head -3 "$work/self-$name.log" | sed 's/^/        /'
      continue
    fi
    if cmp -s "$work/host-$name.nir" "$scratch/$name.nir"; then
      same=$((same+1)); echo "[ok]   $name"
    else
      differ=$((differ+1)); bad="$bad $name"
      echo "[FAIL] $name: $(cmp "$work/host-$name.nir" "$scratch/$name.nir" 2>&1 | head -1)"
    fi
  done

  echo
  echo "self-run: $same identical, $differ different, $skipped skipped"
  [ -n "$bad" ] && echo "differ:$bad"
  [ $differ -eq 0 ]
  exit $?
fi

cases=""
if [ "$mode" = one ]; then
  for c in "$@"; do cases="$cases $c"; done
else
  for src in $tus; do cases="$cases $(basename "$src" .c)"; done
fi

ok=0; bad=0; failed=""
for name in $cases; do
  src="$root/wcc/$name.c"
  if [ ! -f "$src" ]; then echo "[FAIL] $name: no such TU"; bad=$((bad+1)); failed="$failed $name"; continue; fi
  if "$wcc" -o /dev/null "$src" > "$work/$name.log" 2>&1; then
    ok=$((ok+1)); echo "[ok]   $name"
  elif ! grep -Ev "^(njvm-cc: undefined: |njvm-cc: [0-9]+ symbol)" "$work/$name.log" | grep -q .; then
    ok=$((ok+1)); echo "[ok]   $name (front end; undefined left to the link)"
  else
    bad=$((bad+1)); failed="$failed $name"
    if [ "$mode" = one ]; then
      sed -e "s|$libc/||g" -e "s|$root/||g" "$work/$name.log" | head -30 | sed "s/^/       /"
    else
      echo "[fail] $name: $(sed -e "s|$libc/||g" -e "s|$root/||g" -e "s/ *\^ error//" "$work/$name.log" | head -1)"
    fi
  fi
done

echo
echo "self-compile: $ok ok, $bad failed"
[ -n "$failed" ] && echo "failed:$failed"
[ $bad -eq 0 ]
