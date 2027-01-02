#!/usr/bin/env bash
set -uo pipefail
export LC_ALL=C
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
wcc=${WCC:-./wcc}
fail=0

compile() {
  local compiler=$1 level=$2 side=$3
  local flags=(-w -Wno-psabi -I test/long_double -c "-O$level" test/long_double/side.c -o "$work/$side.o")
  [ "$side" = first ] && flags+=(-DIS_FIRST)
  if [ "$compiler" = wcc ]; then
    "$wcc" "--target=$target" "${flags[@]}"
  else
    "$host_cc" -std=gnu11 "${flags[@]}"
  fi
}

check_target() {
  local target=$1 host_cc=$2 run=$3 level pairing first_by second_by
  compile host 1 first && compile host 1 second && "$host_cc" $link_flags "$work/first.o" "$work/second.o" -o "$work/host" -lm || exit 2
  $run "$work/host" >"$work/expected" || exit 2
  for level in 0 1 2; do
    for pairing in "wcc wcc" "wcc host" "host wcc"; do
      read -r first_by second_by <<<"$pairing"
      rm -f "$work/program"
      if compile "$first_by" $level first && compile "$second_by" $level second &&
         "$host_cc" $link_flags "$work/first.o" "$work/second.o" -o "$work/program" -lm &&
         $run "$work/program" >"$work/out" && diff "$work/expected" "$work/out"; then
        echo "[PASS] long double on $target, first by $first_by, second by $second_by, -O$level"
      else
        echo "[FAIL] long double on $target, first by $first_by, second by $second_by, -O$level"
        fail=1
      fi
    done
  done
}

if [ "$(uname)" != Linux ]; then
  echo "[SKIP] long double is a double on this host"
  exit 0
fi
link_flags=
check_target native "${CC:-cc}" ""
if [ "$(uname -sm)" = 'Linux x86_64' ]; then
  if command -v aarch64-linux-gnu-gcc >/dev/null && command -v qemu-aarch64 >/dev/null; then
    link_flags=-static
    check_target linux-arm64 aarch64-linux-gnu-gcc qemu-aarch64
  else
    echo "[SKIP] long double on linux-arm64: no cross compiler or emulator"
  fi
fi
exit $fail
