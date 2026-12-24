#!/bin/sh
# The sanitizers instrument the code the compiler generates (#280; docs/design/memory-safety.md "Sanitizers"): clang
# instruments a function of LLVM IR only when it carries the sanitizer's attribute, so
#   1. with -fsanitize=address|thread|memory|hwaddress in EIDER_CFLAGS (where --sanitize and --race put theirs) every
#      function of the emitted IR has the attribute, and without one the IR is what it is with no flag at all;
#   2. under AddressSanitizer a heap use-after-free (uaf.ei) and a store past the end (oob.ei) made by generated code
#      are reported, and a program with no bug (clean.ei) gives its output with no report;
#   3. under ThreadSanitizer a data race between two threads in generated code (race.ei) is reported, and clean.ei is clean.
# The language allows none of the three bugs: hooks.c, test-only C, breaks an invariant behind the compiler's back.
# Usage: sh tests/safety/san/run.sh [eiderc]   (default: scripts/ei)
cd "$(dirname "$0")/../../.." || exit 1
E=${1:-scripts/ei}
D=tests/safety/san
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CC=${CC:-cc}
export EIDER_CACHE=${EIDER_CACHE:-off}
fail=0

# 1. the attributes
attrs() { # flags attribute: every `define` has it
  EIDER_CFLAGS="$1" $E emit-llvm $D/clean.ei > "$T/a.ll" 2>"$T/a.err" || { echo "FAIL safety san: emit-llvm with EIDER_CFLAGS=$1"; head -3 "$T/a.err"; fail=1; return; }
  n=$(grep -c '^define ' "$T/a.ll"); m=$(grep '^define ' "$T/a.ll" | grep -c " $2 ")
  others=$(grep '^define ' "$T/a.ll" | grep -o ' sanitize_[a-z]*' | grep -vc "^ $2\$")
  if [ "$n" -gt 0 ] && [ "$n" = "$m" ] && [ "$others" = 0 ]; then return; fi
  echo "FAIL safety san: EIDER_CFLAGS=$1: $m of $n functions have $2 ($others other sanitize attributes)"; fail=1
}
attrs "-fsanitize=address" sanitize_address
attrs "-O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -g" sanitize_address
attrs "-fsanitize=thread -g" sanitize_thread
attrs "-fsanitize=memory" sanitize_memory
attrs "-fsanitize=hwaddress" sanitize_hwaddress
attrs "-fsanitize=address -fno-sanitize=address -fsanitize=thread" sanitize_thread
$E emit-llvm $D/clean.ei > "$T/plain.ll" 2>/dev/null
for fl in "-fsanitize=undefined" "-fsanitize=address -fno-sanitize=address" "-O1 -g"; do
  EIDER_CFLAGS="$fl" $E emit-llvm $D/clean.ei > "$T/b.ll" 2>/dev/null
  if ! cmp -s "$T/plain.ll" "$T/b.ll" || grep -q 'sanitize_' "$T/b.ll"; then echo "FAIL safety san: EIDER_CFLAGS=$fl changes the IR"; fail=1; fi
done
[ $fail = 0 ] && echo "ok   safety san: every function of the IR carries the attribute of the sanitizer asked for, and none without one"

# EIDER_SANITIZERS=0 (verify.sh's release scope): no sanitizer runs, which qualification does; not a skip
[ "${EIDER_SANITIZERS:-1}" = 0 ] && exit $fail

# 2 and 3. A sanitizer is tried when $CC can build and run a program with it (threads, no longjmp: nothing here traps)
printf '#include <pthread.h>\nstatic void *w(void *p) { return p; }\nint main(void) { pthread_t t; if (pthread_create(&t, 0, w, 0)) return 1; pthread_join(t, 0); return 0; }\n' > "$T/probe.c"
works() { $CC -fsanitize=$1 -pthread -o "$T/probe" "$T/probe.c" 2>/dev/null && "$T/probe" >/dev/null 2>&1; }
build() { # sanitizer program: the hooks and the program, with the sanitizer
  $CC -c -O1 -fPIC -fsanitize=$1 -o "$T/hooks_$1.o" $D/hooks.c && rm -f "$T/libsanhooks.a" && ar rcs "$T/libsanhooks.a" "$T/hooks_$1.o" || return 1
  EIDER_CFLAGS="-fsanitize=$1 -g -L$T" $E build $D/$2.ei -l sanhooks -o "$T/$2" > "$T/build.log" 2>&1
}
# ThreadSanitizer keeps only the last few accesses of each word, so a single run of a racy program can end without a report
# (race.ei: about 6 runs of 100): such a program is run again, up to 6 times, until a run fails. A run that did
# report is the one that is checked, and no report in any run is a failure
reports() { # sanitizer program text... : the program, built with the sanitizer, prints each text and not "not reached"
  s=$1; p=$2; shift 2
  if ! build $s $p; then echo "FAIL safety san: $p does not build with -fsanitize=$s"; head -5 "$T/build.log"; fail=1; return; fi
  tries=1; [ $s = thread ] && tries=6
  while :; do
    got=$(ASAN_OPTIONS="detect_leaks=0" TSAN_OPTIONS="halt_on_error=1 exitcode=66" "$T/$p" 2>&1); rc=$?
    tries=$((tries - 1))
    if [ $rc != 0 ] || [ $tries = 0 ]; then break; fi
  done
  ok=1
  for text in "$@"; do printf '%s\n' "$got" | grep -q -- "$text" || { ok=0; echo "FAIL safety san: $p under -fsanitize=$s: no \"$text\" in"; }; done
  if printf '%s\n' "$got" | grep -q "not reached" || [ $rc = 0 ]; then ok=0; echo "FAIL safety san: $p under -fsanitize=$s went on (exit $rc):"; fi
  if [ $ok = 1 ]; then echo "ok   safety san: $p: $1"; else printf '%s\n' "$got" | head -8; fail=1; fi
  rm -f "$T/$p"
}
clean() { # sanitizer runs
  if ! build $1 clean; then echo "FAIL safety san: clean does not build with -fsanitize=$1"; head -5 "$T/build.log"; fail=1; return; fi
  bad=0; i=0
  while [ $i -lt $2 ]; do
    i=$((i + 1))
    got=$(ASAN_OPTIONS="detect_leaks=1" TSAN_OPTIONS="halt_on_error=1 exitcode=66" "$T/clean" 2>&1)
    [ "$got" = "$(cat $D/clean.out)" ] || { bad=1; printf '%s\n' "$got" | diff $D/clean.out - | head -8; }
  done
  if [ $bad = 0 ]; then echo "ok   safety san: a program with no bug under -fsanitize=$1 ($2 runs, no report)"; else echo "FAIL safety san: clean under -fsanitize=$1"; fail=1; fi
  rm -f "$T/clean"
}
if works address; then
  reports address uaf "AddressSanitizer: heap-use-after-free" "^READ of size 1 "
  reports address oob "AddressSanitizer: use-after-poison" "^WRITE of size 1 "
  clean address 2
else
  echo "skip safety san: AddressSanitizer: $CC cannot build and run a program with -fsanitize=address"
fi
if works thread; then
  reports thread race "ThreadSanitizer: data race" "Write of size 1 " "ead of size 1 "
  clean thread 4
else
  echo "skip safety san: ThreadSanitizer: $CC cannot build and run a program with -fsanitize=thread"
fi
exit $fail
