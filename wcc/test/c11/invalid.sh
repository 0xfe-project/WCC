#!/usr/bin/env bash
set -uo pipefail
export LC_ALL=C
cd "$(dirname "$0")/../.."
wcc=${WCC:-./wcc}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
fail=0
target=native

expect_diagnostic() {
  local name=$1 expected=$2 input=$3 status=0
  "$wcc" --target=$target -c "$input" -o "$work/out.o" >"$work/log" 2>&1 || status=$?
  if ((status == 1)) && grep -qF -- "$expected" "$work/log"; then
    echo "[PASS] $name"
  else
    echo "[FAIL] $name: exit $status, expected \"$expected\", got: $(tail -1 "$work/log")"
    fail=1
  fi
}

reject() {
  printf '%s\n' "$2" >"$work/input.c"
  expect_diagnostic "$2" "$1" "$work/input.c"
}

accept() {
  printf '%s\n' "$2" >"$work/input.c"
  if "$wcc" --target=$target -c "$work/input.c" -o "$work/out.o" >"$work/log" 2>&1; then
    echo "[PASS] $1"
  else
    echo "[FAIL] $1: $(tail -1 "$work/log")"
    fail=1
  fi
}

mkdir "$work/directory"
expect_diagnostic "a directory as input" "cannot read file" "$work/directory"

reject "unclosed char literal" "#define TEXT don't
int x = TEXT;"
reject "unclosed string literal" 'char *s = "abc;'
reject "empty char literal" "int x = '';"

reject "unclosed attribute" "int x __attribute__((unused"
reject "unclosed attribute" "int x __attribute__((unused,"
reject "expected ')'" "int f(void) { int x __attribute__((aligned(4"
reject "macro name" "#ifdef"
reject "macro name" "#ifndef
#endif"
reject "expected a filename" "#define HEADER HEADER
#include HEADER"

reject "array size" "typedef char assertion[(1 == 2) ? 1 : -1];"
reject "array size" "extern char check[1 - 2 * (sizeof(int) != 8)];"
reject "variable length array" "int n; int a[n];"
reject "variable length array" "int f(int n) { static int a[n]; return a[0]; }"
reject "variable length array" "int f(int n) { struct { int a[n]; } s; return sizeof s; }"

reject "bit-field width" "struct S { int : -1; };"
reject "bit-field width" "struct S { int a : 33; };"
reject "bit-field width" "struct S { int a : 0; };"
reject "integer type" "struct S { float a : 3; };"

reject "incomplete type" "int size = sizeof(struct Unknown);"
reject "incomplete type" "extern int a[]; int size = sizeof a;"
reject "incomplete type" "struct Unknown x;"
reject "incomplete type" "struct Unknown x = {1};"
reject "incomplete type" "struct S { struct Unknown x; int y; };"
reject "incomplete type" "struct S { int a[]; int y; };"
reject "incomplete type" "int f(void) { int a[2][] = {{1}, {2}}; return a[0][0]; }"
reject "incomplete type" "struct Unknown *p; int f(void) { return p->a; }"

reject "duplicate case" "int f(int x) { switch (x) { case 1: case 2: case 1: return 1; } return 0; }"
reject "duplicate case" "int f(int x) { switch (x) { case 1 ... 5: return 2; case 3: return 1; } return 0; }"
reject "multiple default" "int f(int x) { switch (x) { default: return 2; default: return 1; } }"

reject "redefinition" "int x = 1; int x = 2;"
reject "redeclared as a different kind" "int f(void); int f;"
reject "redeclaration" "int f(void) { int a; long a; return a; }"

reject "incompatible" "struct A { int x; } a; struct B { int x; } b; void f(void) { a = b; }"
reject "incompatible" "struct A { int x; } a; void f(void) { a = 1; }"
reject "incompatible" "struct A { int x; } a; int f(void) { return a; }"
reject "incompatible" "struct A { int x; } a; int f(void) { int x = a; return x; }"
reject "incompatible" "struct A { int x; } f(void) { return 1; }"
reject "incompatible" "struct A { int x; }; void g(struct A); void f(void) { g(1); }"

reject "nested functions" "int f(void) { int g(void) { return 1; } return g(); }"
reject "compile-time constant" "int x; char a[2]; int f(int y) { switch (y) { case (long)&x: return 1; } return 0; }"
reject "compile-time constant" "int f(void) { int a[2]; static int *p = a; return *p; }"
reject "compile-time constant" "int f(void) { static const int t[] = {&&a - &&b}; a: b: return t[0]; }"

target=wasm32-wasi
reject "an atomic object" "_Atomic __int128 x; int main(void) { x = 3; return (int)x; }"
reject "an atomic object" "_Atomic struct { long long a, b; } x, y; int main(void) { __c11_atomic_store(&x, y, 5); return 0; }"

target=linux-x86_64
long_double="long double passed between wcc and other C code"
reject "$long_double" "int printf(const char *, ...); void f(long double x) { printf(\"%Lg\", x); }"
reject "$long_double" "int sscanf(const char *, const char *, ...); long double f(void) { static long double x; sscanf(\"1\", \"%Lg\", &x); return x; }"
reject "$long_double" "long double sqrtl(long double); static double f(double x) { return sqrtl(x); } double g(void) { return f(1); }"
reject "$long_double" "struct S { long double x[2]; }; void g(struct S); void f(void) { struct S s = {{1}}; g(s); }"
reject "$long_double" "double f(long double (*g)(int)) { return g(1); }"
reject "$long_double" "long double exported(void) { return 1; }"
accept "a long double that stays within wcc" "
typedef struct { long long a; long double b; } max_align_t;
long double strtold(const char *, char **); int printf(const char *, ...); void *memcpy(void *, const void *, unsigned long);
static long double half(long double x) { return x / 2; }
static double sum(int n, ...) { __builtin_va_list ap; (void)ap; return n; }
int main(void) { long double x = half(3), y; memcpy(&y, &x, sizeof x); return printf(\"%g\", (double)y) + (int)sum(1, x); }"

exit $fail
