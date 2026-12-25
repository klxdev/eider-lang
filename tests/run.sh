#!/bin/sh
# Runs every tests/run/*.ei and compares stdout with the .out file next to it.
# Extra flags (e.g. sanitizers, for clang on the IR and $CC on the core) come from $EIDER_CFLAGS.
# They run at the same time, at most $RUN_JOBS at once (default: half the CPUs, at least 2); the lines
# are in the order of the files.
# EIDER=<compiler> picks the compiler (default: scripts/ei, the seed's eiderc).
cd "$(dirname "$0")/.." || exit 1
E=${EIDER:-scripts/ei}
if [ "$1" = --one ]; then
  got=$($E run "$3" 2>&1)
  if [ "$got" = "$(cat "${3%.ei}.out")" ]; then echo "ok   $3"; else echo "FAIL $3"; fi >"$2/$(basename "$3")"
  exit 0
fi
J=${RUN_JOBS:-$(n=$(($(nproc 2>/dev/null || echo 4) / 2)); [ "$n" -lt 2 ] && n=2; echo "$n")}
R=$(mktemp -d)
trap 'rm -rf "$R"' EXIT
# (scripts/ei builds the compiler on first use: once, before they start)
$E --help >/dev/null 2>&1
printf '%s\n' tests/run/*.ei | xargs -P "$J" -I{} sh tests/run.sh --one "$R" {}
fail=0
for f in tests/run/*.ei; do
  # a run that left no line did not finish
  l=$(cat "$R/$(basename "$f")" 2>/dev/null)
  case $l in "ok   "*) echo "$l" ;; *) echo "FAIL $f"; fail=1 ;; esac
done
exit $fail
