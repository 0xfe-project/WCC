build_vendor_chibicc() {
  cp -R "$root/vendor/chibicc/." "$1/" && make -C "$1" clean >/dev/null &&
    { [ -z "${2:-}" ] || "$2" "$1"; } &&
    make -C "$1" chibicc >"$1/build.log" 2>&1 && return
  echo "FAIL: cannot build vendor chibicc"
  grep -A3 error "$1/build.log"
  exit 1
}

vendor_include_flags=("-I$root/vendor/chibicc/include" "-I$root/vendor/chibicc" "-I$root/vendor/chibicc/test" "-I$test_dir/sysinc")
