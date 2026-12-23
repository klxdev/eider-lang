#!/bin/sh
# C code that a program links calls the program's `export fn`s back (#289; docs/compiler.md "C8.123").
# Usage: sh tests/export/callback/run.sh [eiderc]   (default: scripts/ei)
#   CB_TARGET=<triple>  builds for a static musl target (EIDER_SYSROOT as docs/site/tooling/cross.md);
#   CB_CC, CB_RUN       the C compiler for the C side, and what runs the programs (an emulator)
cd "$(dirname "$0")/../../.." || exit 1
E=${1:-${EIDER:-scripts/ei}}
D=tests/export/callback
T=$(mktemp -d) || exit 1
trap 'rm -rf "${T:?}"' EXIT
C=${CB_CC:-${CC:-cc}}
flags="${EIDER_CFLAGS:-}"
export EIDER_CACHE=off
fail() { echo "FAIL export callback: $*"; exit 1; }
# cc_lib NAME SOURCE FLAGS...: lib<NAME>.a
cc_lib() { n=$1; src=$2; shift 2; $C -c -O2 -fPIC $flags "$@" -o "$T/$n.o" "$D/$src" && ar rcs "$T/lib$n.a" "$T/$n.o" || fail "cannot build $src"; }
cc_lib cb cb.c
cc_lib div div.c
cc_lib own div.c -DOWN
EIDER_CFLAGS="$flags -L$T"; export EIDER_CFLAGS
build() { $E build "$@" ${CB_TARGET:+--target $CB_TARGET} > "$T/log" 2>&1 || { cat "$T/log"; fail "$*"; }; }
same() { [ "$2" = "$3" ] || { echo "$2"; fail "$1: output differs"; }; }
want=$(cat $D/host.out)

for how in "" -g "--no-opt"; do
  [ -n "$how" ] && ! $E --help 2>&1 | grep -q -e "$how" && continue
  build $D/host.ei -l cb $how -o "$T/host"
  same "host.ei $how" "$(${CB_RUN:-} "$T/host" 2>&1)" "$want"
done
same "one worker" "$(EIDER_WORKERS=1 ${CB_RUN:-} "$T/host" 2>&1)" "$want"
same "threads for tasks" "$(EIDER_TASKS=threads ${CB_RUN:-} "$T/host" 2>&1)" "$want"

# a trap in a callback ends the process, contained by neither a catch nor a test
build $D/trap.ei -l div -o "$T/trap"
got=$(${CB_RUN:-} "$T/trap" 2>&1); rc=$?
[ $rc = 101 ] || fail "a trap in a callback: exit $rc, not 101 ($got)"
case $got in "eider: runtime error: division by zero ("*"trap.ei:"*) ;; *) fail "a trap in a callback says: $got" ;; esac

# C code with an eider_host_div of its own keeps it
build $D/trap.ei -l own -o "$T/own"
same "C's own symbol" "$(${CB_RUN:-} "$T/own" 2>&1)" "ok"

# and a program whose `extern "c"` binds eider_host_div calls the one it links
build $D/bind.ei -l own -o "$T/bind"
same "an extern of the same symbol" "$(${CB_RUN:-} "$T/bind" 2>&1)" "7
5"

if [ -z "$CB_TARGET" ]; then
  # run (-O0; clang may warn on stderr about a -L it has no use for) and test
  same "run" "$($E run $D/host.ei -l cb 2>"$T/log")" "$want"
  $E test $D/trap.ei -l div 2>&1 | grep -q "1 tests, 0 failed" || fail "eiderc test"
  # C in a shared library
  $C -shared $flags -o "$T/libcbso.so" "$T/cb.o" || fail "cannot link libcbso.so"
  build $D/host.ei -l cbso -o "$T/hostso"
  same "a shared library" "$(LD_LIBRARY_PATH=$T "$T/hostso" 2>&1)" "$want"
  # build --lib with -l and -L in EIDER_CFLAGS: the shared library links
  build --lib $D/lib.ei -l div -o "$T/half"
  printf '#include "half.h"\nint main(void) { return eider_half(84); }\n' > "$T/use.c"
  $C $flags -I"$T" -o "$T/use" "$T/use.c" -L"$T" -lhalf || fail "a program with libhalf.so"
  LD_LIBRARY_PATH=$T "$T/use"; [ $? = 42 ] || fail "build --lib -l: wrong result"
fi
echo "ok   export callback (C calls a program's export fns back)"
