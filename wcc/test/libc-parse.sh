#!/bin/bash

set -u

. "$(dirname "$0")/prerequisites.sh"
build_wcc
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

skip_reason() {
  case "$1" in
    src/__init_tls.c)
      echo "single-threaded runtime: the TLS block is a link-time constant and is never copied, so there is nothing to initialise; and the file reaches that conclusion through inline asm (global.get __stack_pointer, local.set %0), which this frontend does not implement";;
    src/pthread_create.c)
      echo "wasi-threads build only: no _REENTRANT in a single-threaded libc, and __thread_list_lock is defined in a file that is not in this tree";;
    *) return 1;;
  esac
}

verbose=0
[ "${1:-}" = "-v" ] && verbose=1

pass=0
total=0
skipped=0
: > "$work/fails"
for src in $(cd "$libc" && find . -name '*.c' | sort); do
  name=${src#./}
  if reason=$(skip_reason "$name"); then
    skipped=$((skipped + 1))
    echo "[skip] $name: $reason" >> "$work/fails"
    continue
  fi
  total=$((total + 1))
  log="$work/${name//\//_}.log"
  if "$wcc" --dump-ast "$libc/$src" > /dev/null 2> "$log"; then
    pass=$((pass + 1))
    [ $verbose -eq 1 ] && echo "[ok]   $name"
  else
    first=$(grep -m1 -e '^ *\^ ' "$log" | sed 's/^ *\^ //')
    [ -z "$first" ] && first=$(grep -m1 -e ' error: ' "$log" | sed 's/^[^:]*:[0-9]*: *//')
    [ -z "$first" ] && first=$(head -1 "$log")
    where=$(grep -m1 -B1 -e '^ *\^ ' "$log" | head -1 | sed -E 's/^([^:]*:[0-9]*):.*/\1/')
    where=$name"  ("$where")"
    echo "[fail] $where: $first" >> "$work/fails"
    [ $verbose -eq 1 ] && echo "[fail] $where: $first"
  fi
done

echo
echo "pass $pass / $total (and $skipped listed as not supported)"
if [ $verbose -eq 0 ]; then
  echo
  cat "$work/fails"
fi
[ $pass -eq $total ]
