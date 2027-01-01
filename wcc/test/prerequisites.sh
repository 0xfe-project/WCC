test_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$test_dir/../.." && pwd)
wcc="$root/wcc/wcc"
libc="$root/wcc-libc"
NOT_RUN=77

not_run() {
  echo "NOT RUN: $1"
  exit $NOT_RUN
}

build_wcc() {
  make -C "$root/wcc" wcc >/dev/null || { echo "FAIL: cannot build wcc"; exit 1; }
}

require_vendor_chibicc() {
  [ -d "$root/vendor/chibicc/test" ] ||
    not_run "vendor/chibicc is absent; git clone https://github.com/rui314/chibicc.git $root/vendor/chibicc"
}

have_njvm_runner() {
  command -v node >/dev/null && [ -x "${NJVM:-}" ]
}

require_njvm_runner() {
  command -v node >/dev/null || not_run "node, which executes the lowered modules, is not installed"
  if [ -z "${NJVM:-}" ]; then
    command -v cargo >/dev/null || not_run "NJVM does not name an njvm binary and cargo is not installed to build one"
    cargo build -q --locked --manifest-path "$root/Cargo.toml" --target-dir "$root/target" -p njvm-io --bin njvm ||
      { echo "FAIL: cannot build njvm"; exit 1; }
    NJVM="$root/target/debug/njvm"
  fi
  [ -x "$NJVM" ] || { echo "FAIL: NJVM=$NJVM is not executable"; exit 1; }
  export NJVM
}

njvm_run() {
  NODE_NO_WARNINGS=1 node "$test_dir/njvm-run.mjs" "$@"
}

within_seconds() {
  perl -e 'alarm shift; exec @ARGV or die "$ARGV[0]: $!\n"' "$@"
}
