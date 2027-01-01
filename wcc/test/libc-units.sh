
libc_units() {
  libc=$1
  skip_unit="src/__init_tls.c
src/pthread_create.c
src/malloc.c
src/crt1-command.c
src/__main_void.c"

  units=""
  while IFS= read -r f; do
    p=${f#./}
    for s in $skip_unit; do [ "$p" = "$s" ] && continue 2; done
    units="$units $libc/$p"
  done < <(cd "$libc" && find . -name "*.c" | LC_ALL=C sort)
}

