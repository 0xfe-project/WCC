#!/usr/bin/env bash
set -uo pipefail
export LC_ALL=C
exec </dev/null
here=$(cd "$(dirname "$0")" && pwd)
bin=$(cd "$(dirname "${WCC:-$here/../wcc}")" && pwd)
wcc=$bin/wcc
aot=$bin/wcc-aot
host_cc=${CC:-cc}
host_ar=${AR:-ar}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/tmp" "$work/src"
export TMPDIR="$work/tmp"
export XDG_CACHE_HOME="$work/cache"
cd "$work/src" || exit 2
fail=0

pass() { echo "[PASS] $1"; }
flunk() {
  echo "[FAIL] $1"
  sed 's/^/       /' "$work/log" 2>/dev/null | head -5
  fail=1
}
check() {
  local name=$1
  shift
  if "$@" >"$work/log" 2>&1; then pass "$name"; else flunk "$name"; fi
}
refuses() {
  local name=$1 pattern=$2 status=0
  shift 2
  "$@" >"$work/log" 2>&1 || status=$?
  if [ $status -gt 0 ] && [ $status -lt 126 ] && grep -q -- "$pattern" "$work/log"; then pass "$name"; else flunk "$name"; fi
}
exits() {
  local expected=$1 status=0
  shift
  "$@" || status=$?
  [ $status = "$expected" ]
}
no_temporaries() { [ -z "$(ls -A "$TMPDIR")" ]; }

echo 'int add(int, int); int main(void) { return add(40, 2); }' >main.c
echo 'int add(int a, int b) { return a + b; }' >add.c

check "-c without -o writes one object per source" "$wcc" -c main.c add.c
check "both objects exist" test -s main.o -a -s add.o
mkdir -p deep
cp add.c deep/inner.c
check "-c names the object in the working directory" "$wcc" -c deep/inner.c
check "the object is not beside the source" test -s inner.o -a ! -e deep/inner.o
echo 'int broken(' >broken.c
rm -f add.o
refuses "one failing source fails the command" "broken.c" "$wcc" -c broken.c add.c
check "the other source is still compiled" test -s add.o -a ! -e broken.o

check "objects link" "$wcc" main.o add.o -o objects
check "linked objects run" exits 42 ./objects
check "a source and an object link" "$wcc" main.c add.o -o mixed
check "the mixed program runs" exits 42 ./mixed
check "a source without main links with an object that has it" "$wcc" --target=native add.c main.o -o mixed2
check "that program runs" exits 42 ./mixed2
"$host_cc" -c add.c -o host_add.o
check "an object of the host compiler links" "$wcc" main.c host_add.o -o hosted
check "the hosted program runs" exits 42 ./hosted
mkdir -p lib
"$host_ar" rcs lib/libadd.a add.o
check "an archive links by path" "$wcc" main.o lib/libadd.a -o archived
check "an archive links by name" "$wcc" main.c -Llib -ladd -o named
check "flags with separate values" "$wcc" main.c -L lib -l add -o separate
check "the archived program runs" exits 42 ./named
if [ "$(uname)" = Darwin ]; then shared=libshared.dylib; else shared=libshared.so; fi
check "-shared builds a library" "$wcc" -shared -fPIC add.c -o $shared
check "a program links with the library" "$wcc" main.c $shared "-Wl,-rpath,$PWD" -o dynamic
check "the program loads the library" exits 42 env LD_LIBRARY_PATH=. ./dynamic
refuses "a linker flag reaches the linker" "no-such-flag" "$wcc" main.o add.o -Wl,--no-such-flag -o flagged
refuses "-Xlinker reaches the linker" "no-such-flag" "$wcc" main.o add.o -Xlinker --no-such-flag -o flagged

refuses "a failed link fails" add "$wcc" main.o -o unresolved
check "a failed link leaves no program" test ! -e unresolved
refuses "a failed link of a source fails" add "$wcc" --target=native main.c -o unresolved
check "no temporary is left" no_temporaries

odd="a dir/it's \$odd; #1 é"
mkdir -p "$odd"
cp main.c "$odd/main file.c"
cp add.c "$odd/-add.c"
check "odd paths compile" "$wcc" -c "$odd/main file.c" -o "$odd/main file.o"
check "odd paths link" "$wcc" "$odd/main file.o" "$odd/-add.c" -o "$odd/program name"
check "odd paths run" exits 42 "$odd/program name"
check "an output that begins with a dash" "$wcc" main.o add.o -o -dash
check "it exists" test -x ./-dash

echo '#pragma once
#define PARTS 2' >once.h
printf '#include "once.h"\nint first(void) { return PARTS; }\n' >once1.c
printf '#include "once.h"\nint first(void); int main(void) { return first() + PARTS; }\n' >once2.c
check "#pragma once holds for one source, not for the command" "$wcc" --target=native once1.c once2.c -o once
check "both sources saw the header" exits 4 ./once

data_program() {
  echo 'extern int shared_value; int answer = 42; static int hidden = 7; int zeros[4]; static int hidden_zeros[4];'
  echo '__attribute__((weak)) int replaceable = 5; int unused_object[64] = {1};'
  for ((i = 0; i < $1; i++)); do echo "int object$i = $i; static int *pointer$i = &object$i; int zero$i;"; done
  echo 'int *to_answer = &answer, *to_hidden = &hidden, *to_zero = &zeros[2], *to_hidden_zero = &hidden_zeros[3];'
  echo 'int *to_replaceable = &replaceable, *to_shared = &shared_value;'
  echo 'int main(void) {'
  echo '  zeros[2] = 3; hidden_zeros[3] = 4; hidden++; replaceable++;'
  echo '  if (*to_answer != 42 || *to_hidden != 8 || *to_zero != 3 || *to_hidden_zero != 4) return 1;'
  echo '  if (*to_replaceable != 6 || *to_shared != 9 || shared_value != 9) return 2;'
  for ((i = 0; i < $1; i++)); do echo "  zero$i = $i; if (object$i != $i || *pointer$i != zero$i) return 3;"; done
  echo '  return answer; }'
}
echo 'int shared_value = 9;' >shared_value.c
"$host_cc" -c shared_value.c -o shared_value.o
echo 'static int *first; int exported; int *pointer = &exported; int main(void) { return *pointer; }' >start.c
check "zero data that begins with a static object compiles" "$wcc" -c start.c -o start.o
check "it links" "$host_cc" start.o -o start
check "it runs" exits 0 ./start
strip_dead=-Wl,--gc-sections
[ "$(uname)" = Darwin ] && strip_dead=-Wl,-dead_strip
for count in 0 20 300; do
  data_program $count >data.c
  for level in 0 2; do
    check "-fdata-sections with $count more objects, -O$level" "$wcc" -O$level -c -fdata-sections data.c -o data.o
    check "it links ($count, -O$level)" "$host_cc" "$strip_dead" data.o shared_value.o -o data
    check "it runs ($count, -O$level)" exits 42 ./data
    if [ $count != 300 ]; then
      check "the unused object is stripped ($count, -O$level)" sh -c '! nm data | grep -q unused_object'
    fi
  done
done

mkdir -p inc
echo '#define FORTY 40' >inc/forty.h
echo '#define TWO 2' >'two parts.h'
printf '#include <stddef.h>\n#include "forty.h"\n#include "two parts.h"\nint main(void) { return FORTY + TWO; }\n' >deps.c
for cache in cold warm; do
  rm -f deps.d
  check "-MMD ($cache cache)" "$wcc" -MMD -MP -Iinc -c deps.c -o deps.o
  printf 'deps.o: \\\n  deps.c \\\n  inc/forty.h \\\n  two\\ parts.h\n\ninc/forty.h:\n\ntwo\\ parts.h:\n' >expected.d
  check "-MMD lists the user's files ($cache cache)" diff expected.d deps.d
done
check "-MD -MF -MT" "$wcc" -MD -MF named.d -MT 'one two' -MQ 'a$b' -Iinc -c deps.c -o deps.o
check "the named file has the named targets" grep -qF 'one two a$$b:' named.d
check "-MM prints a rule and compiles nothing" sh -c 'rm -f deps.o; "$0" -MM -Iinc deps.c | grep -q "^deps.o:" && test ! -e deps.o' "$wcc"
printf 'deps.o:\n\ttouch rebuilt\n-include named.d\n' >deps.mk
check "make reads the file" make -f deps.mk -n deps.o

echo 'int main(void) { return FORTY + 2; }' >forced.c
check "-include" "$wcc" --target=native -include inc/forty.h forced.c -o forced
check "the forced header is read" exits 42 ./forced
echo '#define FORTY 41' >inc/other.h
check "another -include" "$wcc" --target=native -include inc/other.h forced.c -o forced
check "another forced header is another compilation" exits 43 ./forced
check "-x c - reads standard input" sh -c '"$0" -x c - -x none add.o -o piped <main.c' "$wcc"
check "the program from standard input runs" exits 42 ./piped
check "-E" sh -c '"$0" -E -Iinc deps.c | grep -q "40 + 2"' "$wcc"
check "-DNAME and -UNAME" sh -c '"$0" -E -DFORTY=1 -UFORTY forced.c | grep -q FORTY' "$wcc"

check "-arch names the processor of a macOS object" "$wcc" -arch x86_64 -c add.c -o arch.o
check "the object is for that processor" sh -c 'test "$(od -An -tx1 -N8 arch.o | tr -d " \n")" = cffaedfe07000001'
refuses "an unknown -arch is refused" "sparc" "$wcc" -arch sparc -c add.c -o refused.o

check "--version" sh -c '"$0" --version | grep -q "^wcc [0-9]"' "$wcc"
check "-v alone" "$wcc" -v
for flag in -S -m32 -fsanitize=address -fshort-enums -Wa,--x -Wp,-MD,x --no-such-flag; do
  refuses "$flag is refused" "$flag" "$wcc" $flag -c main.c -o refused.o
done
refuses "an unknown language is refused" "c++" "$wcc" -x c++ -c main.c -o refused.o
refuses "assembly is refused" "x.s" "$wcc" -c x.s -o refused.o
refuses "a module is refused" "x.nir" "$wcc" x.nir -o refused.o
check "nothing refused was written" test ! -e refused.o
cp main.c precious.c
refuses "an output that is an input is refused" "precious.c" "$wcc" -c precious.c -o precious.c
check "the input survives" cmp main.c precious.c

"$wcc" --target=native -c add.c -o add.o
mkdir capture
cp "$wcc" capture/wcc
printf '#!/bin/sh\ncat >"$MODULE"\n' >capture/wcc-aot
chmod +x capture/wcc-aot
MODULE=$PWD/add.nir capture/wcc -c add.c -o unused.o
size=$(wc -c <add.nir | tr -d ' ')
bad=0
for ((length = 0; length < size; length += 4)); do
  status=0
  head -c $length add.nir | "$aot" -c truncated.o 2>"$work/log" || status=$?
  if [ $status != 1 ] || [ -e truncated.o ] || ! grep -q '^wcc-aot: ' "$work/log"; then bad=1; break; fi
done
if [ $bad = 0 ]; then pass "every truncated module is an error"; else flunk "every truncated module is an error"; fi
refuses "an unknown flag of wcc-aot" "--bogus" "$aot" --bogus out

printf '#!/bin/sh\nexit 7\n' >capture/wcc-aot
check "the status of wcc-aot is the status of wcc" exits 7 capture/wcc -c add.c -o unused.o
rm capture/wcc-aot
refuses "a missing wcc-aot is named" "capture/wcc-aot" capture/wcc -c add.c -o unused.o

cat >module.c <<'EOF'
int puts(const char *);
struct S { int a[9]; };
static int twice(int x) { return 2 * x; }
static int zeros[4], *last = &zeros[3];
int main(void) {
  struct S a = {{0, 21}}, b;
  int (*f)(int) = twice;
  b = a;
  return f(b.a[1]) + *last;
}
EOF
for level in 0 2; do
  check "--emit-njvm writes a module" "$wcc" --target=native --emit-njvm module.c -o module.nir
  check "wcc-aot reads it, -O$level" sh -c '"$0" -O'$level' -c module.o <module.nir' "$aot"
  check "its object links" "$host_cc" module.o -o module
  check "the program runs" exits 42 ./module
done

for i in $(seq 400); do echo "int f$i(int x) { return x * $i; }"; done >large.c
for mode in "-c" "--target=native --emit-njvm" "-E"; do
  rm -f large.out
  refuses "a write that fails is an error ($mode)" "cannot\|failed" \
    bash -c 'trap "" XFSZ; ulimit -f 4; WNJR_CACHE=0 "$@"' limited "$wcc" $mode large.c -o large.out
  check "no partial output is left ($mode)" test ! -e large.out
done

printf '#!/bin/sh\ncat >"$MODULE"\n' >capture/wcc-aot
chmod +x capture/wcc-aot
MODULE=$PWD/large.nir capture/wcc -c large.c -o unused.o
refuses "an object write that fails is an error" "cannot write" \
  bash -c 'trap "" XFSZ; ulimit -f 4; "$1" -c large.o <large.nir' limited "$aot"
check "no partial object is left" test ! -e large.o

rm -f "$TMPDIR"/*
mkfifo blocked.o
"$wcc" main.c blocked.o -o interrupted 2>/dev/null &
compiler=$!
for ((tries = 0; tries < 100; tries++)); do
  if ! no_temporaries; then break; fi
  sleep 0.05
done
if no_temporaries; then flunk "the link was reached"; fi
sleep 0.2
kill -TERM $compiler
status=0
wait $compiler || status=$?
if [ $status = 143 ] && no_temporaries; then pass "an interrupted link leaves no temporary"; else flunk "an interrupted link leaves no temporary ($status)"; fi
: 1<>blocked.o

mkdir project
cd project || exit 2
cat >Makefile <<'EOF'
CFLAGS = -O2 -g -Wall -MMD -MP -Iinclude -DSCALE=1
objects = main.o $(patsubst %,part%.o,0 1 2 3 4 5 6 7)
app: main.o libparts.a
	$(CC) $(LDFLAGS) -o $@ main.o -L. -lparts
libparts.a: $(filter part%,$(objects))
	$(AR) rcs $@ $^
-include $(objects:.o=.d)
EOF
mkdir include
echo '#define BASE 0' >include/base.h
{
  for i in 0 1 2 3 4 5 6 7; do echo "int part$i(void);"; done
  echo 'int main(void) { return part0() + part1() + part2() + part3() + part4() + part5() + part6() + part7(); }'
} >main.c
for i in 0 1 2 3 4 5 6 7; do printf '#include "base.h"\nint part%s(void) { return BASE + %s * SCALE; }\n' $i $i >part$i.c; done
check "make -j builds a project" make -j4 CC="$wcc" AR="$host_ar"
check "the project runs" exits 28 ./app
sleep 1
echo '#define BASE 1' >include/base.h
check "make rebuilds after a header edit" make -j4 CC="$wcc" AR="$host_ar"
check "the rebuilt project runs" exits 36 ./app
check "the project left no temporary" no_temporaries

exit $fail
