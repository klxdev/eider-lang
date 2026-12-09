#!/bin/sh
# The runtime capability sandbox at the level of Eider programs (#84;
# docs/design/runtime-sandbox.md): programs built with `eiderc build|run --sandbox`.
#   - declared.ei (io, fs, clock, threads) gives the same output with the sandbox as without,
#     on tasks, on threads and without io_uring, and /proc says the filter is there; without
#     the flag, and with EIDER_SANDBOX=off, nothing is installed;
#   - unmanaged_file.ei and unmanaged_socket.ei (io, ffi) reach for a file and a socket through
#     the core's C functions: with the sandbox they are stopped (exit 101, the capability by
#     name), without it they succeed;
#   - net_only.ei (io, net) and children.ei (io, fs, net) run under the sandbox;
#   - unmanaged_net_read.ei (io, net, ffi): with `net` and no `fs`, Landlock keeps reading to the
#     resolver's files (X.out); without Landlock reading is not confined (X.nolandlock.out);
#   - pkg/ has `sandbox = true` in its eider.toml; --no-sandbox overrides it;
#   - EIDER_SANDBOX=report and =strict; the flag's usage errors; the generated `main`;
#   - every tests/std program gives its .out built with --sandbox too (the filter's list is
#     checked against what the runtime and std really do, not against what was guessed).
# X.out is the output with the sandbox, X.plain.out without (stdout and stderr, then `exit N`).
#
# EIDERC is the compiler (default target/eiderc-next, what scripts/test-compiler.sh builds).
# Where the kernel refuses a seccomp filter (some containers) the legs that need one are
# skipped with that reason; the programs still have to run. Linux only.
cd "$(dirname "$0")/../.." || exit 1
ei=${EIDERC:-target/eiderc-next}
if [ ! -x "$ei" ]; then echo "skip sandbox: no compiler at $ei (set EIDERC)"; exit 0; fi
if [ "$(uname -s)" != Linux ]; then echo "skip sandbox: the backend is Linux's (seccomp, Landlock)"; exit 0; fi
EIDER_ROOT=$(pwd); export EIDER_ROOT
unset EIDER_SANDBOX EIDER_TASKS EIDER_IO_URING
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
fail=0
d=tests/sandbox

# run NAME WANT [ENV=VALUE]... -- ARGS...: `eiderc run ARGS` gives the file WANT
run() {
  name=$1; want=$2; shift 2
  envs=
  while [ "$1" != -- ]; do envs="$envs $1"; shift; done
  shift
  got=$(env $envs "$ei" run "$@" </dev/null 2>&1; echo "exit $?")
  # the C library spells open(2) as open or as openat
  got=$(printf '%s\n' "$got" | sed 's/system call open needs/system call openat needs/')
  if [ "$got" = "$(cat "$want")" ]; then echo "ok   sandbox: $name"; else echo "FAIL sandbox: $name"; printf '%s\n' "$got" | diff "$want" - 2>/dev/null || printf '%s\n' "$got"; fail=1; fi
}

# the seccomp filters this shell already has (a container's): the programs count from there
base=$(awk '/^Seccomp_filters:/ { print $2 }' /proc/self/status 2>/dev/null)
if [ -z "$base" ]; then echo "skip sandbox: /proc/self/status has no Seccomp_filters line (Linux before 5.9): the programs cannot count their filters"; exit 0; fi

# (d) without the flag nothing is installed, and the generated `main` does not mention the sandbox
mkdir "$T/w" "$T/u"
run "declared.ei without --sandbox: no filter" $d/declared.plain.out -- $d/declared.ei "$T/w" $base
run "unmanaged_file.ei without --sandbox: the file is made" $d/unmanaged_file.plain.out -- $d/unmanaged_file.ei "$T/u"
run "unmanaged_socket.ei without --sandbox: the socket opens" $d/unmanaged_socket.plain.out -- $d/unmanaged_socket.ei
if "$ei" emit-llvm $d/declared.ei 2>/dev/null | grep -q ec_sandbox; then echo "FAIL sandbox: a program built without --sandbox calls ec_sandbox"; fail=1
else echo "ok   sandbox: a program built without --sandbox does not call ec_sandbox"; fi
# the capability set of `main` as the runtime gets it: io 1, clock 2, fs 4, threads 16; ffi 32 and unmanaged code 65536
if "$ei" emit-llvm --sandbox $d/declared.ei 2>/dev/null | grep -q 'call void @ec_sandbox(i64 23)' &&
  "$ei" emit-llvm --sandbox $d/unmanaged_socket.ei 2>/dev/null | grep -q 'call void @ec_sandbox(i64 65569)'; then
  echo "ok   sandbox: the generated main passes the capabilities of main to ec_sandbox"
else echo "FAIL sandbox: the generated main does not pass the capabilities of main"; fail=1; fi
# usage
"$ei" test --sandbox $d/declared.ei >"$T/usage" 2>&1; u1=$?
"$ei" build --sandbox --profile $d/declared.ei -o "$T/x" >>"$T/usage" 2>&1; u2=$?
"$ei" build --sandbox --lib $d/declared.ei -o "$T/x" >>"$T/usage" 2>&1; u3=$?
if [ "$u1$u2$u3" = 222 ] && [ "$(grep -c sandbox "$T/usage")" = 3 ]; then echo "ok   sandbox: --sandbox with test, --profile or --lib is a usage error"
else echo "FAIL sandbox: --sandbox with test, --profile or --lib (exit $u1 $u2 $u3)"; cat "$T/usage"; fail=1; fi

# (c) the opt-out
run "declared.ei --sandbox with EIDER_SANDBOX=off: no filter" $d/declared.plain.out EIDER_SANDBOX=off -- --sandbox $d/declared.ei "$T/w" $base
run "unmanaged_file.ei --sandbox with EIDER_SANDBOX=off" $d/unmanaged_file.plain.out EIDER_SANDBOX=off -- --sandbox $d/unmanaged_file.ei "$T/u"

# is there a filter to be had?
rep=$(EIDER_SANDBOX=report "$ei" run --sandbox $d/declared.ei "$T/w" $base 2>&1 | grep '^eider: sandbox:')
case $rep in
  "eider: sandbox: seccomp allow-list, landlock "*", capabilities io clock fs threads") have=1; echo "ok   sandbox: EIDER_SANDBOX=report: ${rep#eider: sandbox: }" ;;
  "eider: sandbox: seccomp not applied"*) have=0 ;;
  *) have=0; echo "FAIL sandbox: EIDER_SANDBOX=report says: $rep"; fail=1 ;;
esac
if [ $have = 0 ]; then
  echo "skip sandbox: the kernel refuses a seccomp filter here: the refusals, /proc's view and strict were not checked"
  # a --sandbox program still runs
  for e in "" EIDER_SANDBOX=strict; do
    got=$(env $e "$ei" run --sandbox $d/net_only.ei 2>&1; echo "exit $?")
    case "$e:$got" in
      :*"ok
exit 0") echo "ok   sandbox: a --sandbox program runs where no filter can be installed" ;;
      EIDER_SANDBOX=strict:*"eider: sandbox: cannot apply"*"exit 101") echo "ok   sandbox: EIDER_SANDBOX=strict refuses to start where no filter can be installed" ;;
      *) echo "FAIL sandbox: net_only.ei --sandbox ($e) where no filter can be installed"; printf '%s\n' "$got"; fail=1 ;;
    esac
  done
  exit $fail
fi

# (b) declared capabilities work unchanged, in every mode of the runtime
run "declared.ei --sandbox" $d/declared.out -- --sandbox $d/declared.ei "$T/w" $base
run "declared.ei --sandbox (EIDER_TASKS=threads)" $d/declared.out EIDER_TASKS=threads -- --sandbox $d/declared.ei "$T/w" $base
run "declared.ei --sandbox (EIDER_IO_URING=off)" $d/declared.out EIDER_IO_URING=off -- --sandbox $d/declared.ei "$T/w" $base
run "declared.ei --sandbox --release" $d/declared.out -- --sandbox --release $d/declared.ei "$T/w" $base
run "net_only.ei --sandbox" $d/net_only.out -- --sandbox $d/net_only.ei
run "children.ei --sandbox" $d/children.out -- --sandbox $d/children.ei
# (a) what main does not declare cannot be reached through C
rm -f "$T/u/made-by-c"
run "unmanaged_file.ei --sandbox: no file" $d/unmanaged_file.out -- --sandbox $d/unmanaged_file.ei "$T/u"
if [ -e "$T/u/made-by-c" ]; then echo "FAIL sandbox: unmanaged_file.ei made its file under the sandbox"; fail=1; fi
run "unmanaged_socket.ei --sandbox: no socket" $d/unmanaged_socket.out -- --sandbox $d/unmanaged_socket.ei
# eider.toml
run "pkg (sandbox = true in eider.toml)" $d/pkg/main.out -- $d/pkg/main.ei $base
run "pkg --no-sandbox" $d/pkg/main.plain.out -- --no-sandbox $d/pkg/main.ei $base
# strict: every layer the capability set calls for, or no start. declared.ei has no `net`, which
# calls for Landlock's TCP rules (ABI 4)
got=$(EIDER_SANDBOX=strict "$ei" run --sandbox $d/declared.ei "$T/w" $base 2>&1; echo "exit $?")
case $rep in
  *"landlock abi "*) ll=1 ;;
  *) ll=0 ;;
esac
if [ $ll = 1 ] && [ "$got" = "$(cat $d/declared.out)" ]; then echo "ok   sandbox: EIDER_SANDBOX=strict with Landlock"
elif printf '%s\n' "$got" | grep -q '^eider: sandbox: cannot apply Landlock' && printf '%s\n' "$got" | grep -q '^exit 101$'; then
  echo "ok   sandbox: EIDER_SANDBOX=strict refuses to start: $(printf '%s\n' "$got" | head -1)"
else echo "FAIL sandbox: EIDER_SANDBOX=strict"; printf '%s\n' "$got"; fail=1; fi
# `net` without `fs`: reading is kept to the resolver's files by Landlock, where there is one
if [ $ll = 1 ]; then run "unmanaged_net_read.ei --sandbox: Landlock keeps reading to the resolver's files" $d/unmanaged_net_read.out -- --sandbox $d/unmanaged_net_read.ei "$T/u"
else
  run "unmanaged_net_read.ei --sandbox without Landlock: reading is not confined" $d/unmanaged_net_read.nolandlock.out -- --sandbox $d/unmanaged_net_read.ei "$T/u"
  echo "skip sandbox: the kernel has no Landlock: the file and TCP rules were not exercised"
fi

# every std test under the sandbox gives its .out (or, where the machine makes a test differ
# from its .out, what it gives here without the sandbox)
n=0; bad=0
for f in tests/std/*.ei; do
  exp="${f%.ei}.out"
  [ -f "$exp" ] || continue
  in="${f%.ei}.in"; [ -f "$in" ] || in=/dev/null
  n=$((n + 1))
  got=$(EIDER_STD_TEST=set "$ei" run --sandbox "$f" <"$in" 2>&1; echo "exit $?")
  [ "$got" = "$(cat "$exp")" ] && continue
  plain=$(EIDER_STD_TEST=set "$ei" run "$f" <"$in" 2>&1; echo "exit $?")
  [ "$got" = "$plain" ] && continue
  bad=$((bad + 1)); echo "FAIL sandbox: $f differs under --sandbox"; printf '%s\n' "$got" | diff "$exp" - 2>/dev/null | head -10
done
if [ $bad = 0 ]; then echo "ok   sandbox: $n std tests give the same output built with --sandbox"; else fail=1; fi
exit $fail
