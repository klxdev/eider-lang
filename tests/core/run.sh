#!/bin/sh
# Builds the C core strictly (warnings are errors) and runs tests/core/rt_test.c against
# core/eider_rt.c: with and without compiler builtins, then under ASan+UBSan and TSan when
# the toolchain has the sanitizer runtimes (skipped with a message otherwise). UBSan in trap
# mode needs no runtime library, so undefined behaviour is checked on every toolchain.
# tests/core/core_test.c (ec_run, ec_read_fd) and tests/core/os_test.c (descriptors, sockets,
# DNS, readiness, time, signals, randomness, processes) run against core/eider_core.c the same
# way. tests/core/prof_test.c runs against the profiling runtime (core/eider_prof.c, eider_rt.c
# built with -DEI_RT_PROFILE) and eider_core.c, plain and under the same sanitizers; and the
# runtime built without the flag must contain none of the profiler.
# tests/core/uring_test.c (the file operations of tasks on io_uring, and their fallbacks) runs on
# Linux against the runtime and the core, plain and under the sanitizers.
# tests/core/sandbox_test.c (the runtime capability sandbox, #84: core/eider_sandbox.inc) runs on
# Linux against the runtime and the core, and built for musl and for AArch64 with zig's cross
# compiler; the table of system call numbers there is checked against <sys/syscall.h> of each
# target. Not under ASan and TSan, whose runtimes make system calls of their own.
cd "$(dirname "$0")/../.." || exit 1
CC=${CC:-cc}
STRICT="-std=c11 -pedantic -Wall -Wextra -Wconversion -Wshadow -Werror"
# the checks run side by side, at most $CORE_JOBS at once (default: half the CPUs, at least 2)
self=tests/core/run.sh
jobs=${CORE_JOBS:-$(n=$(($(nproc 2>/dev/null || echo 4) / 2)); [ "$n" -lt 2 ] && n=2; echo "$n")}
. scripts/side-by-side.sh
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
fail=0

# huge allocations must fail (and trap), not abort inside the sanitizer
ASAN_OPTIONS=allocator_may_return_null=1; export ASAN_OPTIONS
TSAN_OPTIONS="allocator_may_return_null=1 halt_on_error=1 die_after_fork=0"; export TSAN_OPTIONS
UBSAN_OPTIONS=halt_on_error=1; export UBSAN_OPTIONS

if mine strict; then
if $CC $STRICT -DEI_RT_COUNT_ALLOCS -c core/eider_rt.c -o "$T/o.o" 2>"$T/log"; then echo "ok   strict core/eider_rt.c (-DEI_RT_COUNT_ALLOCS)"; else echo "FAIL strict core/eider_rt.c (-DEI_RT_COUNT_ALLOCS)"; cat "$T/log"; fail=1; fi
if $CC $STRICT -DEI_RT_PROFILE -c core/eider_rt.c -o "$T/o.o" 2>"$T/log"; then echo "ok   strict core/eider_rt.c (-DEI_RT_PROFILE)"; else echo "FAIL strict core/eider_rt.c (-DEI_RT_PROFILE)"; cat "$T/log"; fail=1; fi
# without the flag the profiler is not there at all (docs/runtime.md "Profiler": zero cost)
if $CC -std=c11 -E -P core/eider_rt.c 2>/dev/null | grep -q 'prof_\|EI_PEV'; then echo "FAIL core/eider_rt.c without -DEI_RT_PROFILE still has profiler code"; fail=1; else echo "ok   core/eider_rt.c without -DEI_RT_PROFILE has no profiler code"; fi
for f in core/eider_core.c core/eider_rt.c; do
  if $CC $STRICT -c "$f" -o "$T/o.o" 2>"$T/log"; then echo "ok   strict $f"; else echo "FAIL strict $f"; cat "$T/log"; fail=1; fi
done
fi

# run NAME FLAGS...: build rt_test with FLAGS and run it
run() {
  mine run "$@" || return
  name=$1; shift
  if ! $CC $STRICT "$@" -o "$T/rt_$name" tests/core/rt_test.c core/eider_rt.c -pthread 2>"$T/log"; then
    echo "FAIL rt ($name): build"; cat "$T/log"; fail=1; return
  fi
  if "$T/rt_$name" >"$T/out" 2>&1; then
    echo "ok   rt ($name): $(tail -1 "$T/out")"
  else
    echo "FAIL rt ($name)"; cat "$T/out"; fail=1
  fi
}

# core NAME FLAGS...: build core_test and os_test with FLAGS and run them (each re-executes
# itself as the child)
core() {
  mine core "$@" || return
  name=$1; shift
  for t in core os ns; do
    if ! $CC $STRICT "$@" -o "$T/${t}_$name" tests/core/${t}_test.c core/eider_core.c -pthread 2>"$T/log"; then
      echo "FAIL $t ($name): build"; cat "$T/log"; fail=1; continue
    fi
    if "$T/${t}_$name" >"$T/out" 2>&1; then
      echo "ok   $t ($name): $(tail -1 "$T/out")"
    else
      echo "FAIL $t ($name)"; cat "$T/out"; fail=1
    fi
  done
}

# task NAME FLAGS...: build task_test (the scheduler) with FLAGS against the runtime and the core
task() {
  mine task "$@" || return
  name=$1; shift
  if ! $CC $STRICT "$@" -o "$T/task_$name" tests/core/task_test.c core/eider_rt.c core/eider_core.c -pthread 2>"$T/log"; then
    echo "FAIL task ($name): build"; cat "$T/log"; fail=1; return
  fi
  if "$T/task_$name" >"$T/out" 2>&1 && "$T/task_$name" threads >>"$T/out" 2>&1; then
    echo "ok   task ($name): $(tail -2 "$T/out" | tr '\n' ' ')"
  else
    echo "FAIL task ($name)"; cat "$T/out"; fail=1
  fi
}

# uring NAME FLAGS...: build uring_test (file I/O of tasks, #41) with FLAGS and run it: it
# re-executes itself with io_uring, with every read or every write sent through the ring, with
# EIDER_IO_URING=off, under seccomp filters that refuse io_uring_setup (EPERM, ENOSYS) or
# epoll_pwait2, and on threads. Linux only.
uring() {
  mine uring "$@" || return
  name=$1; shift
  [ "$(uname -s)" = Linux ] || return
  if ! $CC $STRICT -DEC_TEST_HOOKS "$@" -o "$T/uring_$name" tests/core/uring_test.c core/eider_rt.c core/eider_core.c -pthread 2>"$T/log"; then
    echo "FAIL uring ($name): build"; cat "$T/log"; fail=1; return
  fi
  if "$T/uring_$name" >"$T/out" 2>&1; then
    echo "ok   uring ($name): $(tail -1 "$T/out")"
  else
    echo "FAIL uring ($name)"; cat "$T/out"; fail=1
  fi
}

# sandbox NAME FLAGS...: build sandbox_test (the runtime capability sandbox, #84) with FLAGS and
# run it: it re-executes itself for each case, and skips the cases that need a seccomp filter
# or Landlock where the kernel has none to give (its last line says which). Linux only.
sandbox() {
  mine sandbox "$@" || return
  name=$1; shift
  [ "$(uname -s)" = Linux ] || return
  if ! $CC $STRICT "$@" -o "$T/sandbox_$name" tests/core/sandbox_test.c core/eider_rt.c core/eider_core.c -pthread 2>"$T/log"; then
    echo "FAIL sandbox ($name): build"; cat "$T/log"; fail=1; return
  fi
  if "$T/sandbox_$name" >"$T/out" 2>&1; then
    echo "ok   sandbox ($name): $(tail -1 "$T/out")"
  else
    echo "FAIL sandbox ($name)"; cat "$T/out"; fail=1
  fi
}

# sandbox_numbers NAME COMPILER...: every system call number of the sandbox's table
# (core/eider_sandbox.inc: S(name, x86-64, AArch64, group)) equals SYS_<name> of the target's
# <sys/syscall.h>, where the header has the name; a call the table says the target lacks has no
# SYS_ name there. Compile-time only.
sandbox_numbers() {
  mine sandbox_numbers "$@" || return
  name=$1; shift
  {
    printf '#define _GNU_SOURCE 1\n#include <sys/syscall.h>\n'
    awk -F'[(,) ]+' '/^  S\(/ {
      printf "#if defined(__x86_64__)\n#define NR %s\n#elif defined(__aarch64__)\n#define NR %s\n#endif\n", $4, $5
      printf "#ifdef SYS_%s\n_Static_assert(NR == SYS_%s, \"%s\");\n#endif\n#undef NR\n", $3, $3, $3
      n++ }
      END { printf "_Static_assert(%d > 200, \"the table was not read\");\nint main(void) { return 0; }\n", n }' core/eider_sandbox.inc
  } > "$T/nr.c"
  if "$@" -c "$T/nr.c" -o "$T/nr.o" 2>"$T/log"; then echo "ok   sandbox ($name): the system call numbers are the target's"
  else echo "FAIL sandbox ($name): system call numbers"; grep error "$T/log" | head -10; fail=1; fi
}

# prof NAME FLAGS...: build prof_test with FLAGS against the profiling runtime and run it
prof() {
  mine prof "$@" || return
  name=$1; shift
  if ! $CC $STRICT -DEI_RT_PROFILE "$@" -I core -o "$T/prof_$name" tests/core/prof_test.c core/eider_rt.c core/eider_core.c -pthread 2>"$T/log"; then
    echo "FAIL prof ($name): build"; cat "$T/log"; fail=1; return
  fi
  if EIDER_PROF="$T/prof_$name.prof" EIDER_PROF_HZ=1000 "$T/prof_$name" "$T/prof_$name.snap" >"$T/out" 2>&1 && grep -q '"reason":"exit"' "$T/prof_$name.prof"; then
    echo "ok   prof ($name): $(tail -1 "$T/out")"
  else
    echo "FAIL prof ($name)"; cat "$T/out"; fail=1
  fi
}

# proftask NAME FLAGS...: the shadow stack across a task's park (#209): the profiling runtime
# with its tasks on 4 workers, parking and moving between them
proftask() {
  mine proftask "$@" || return
  name=$1; shift
  if ! $CC $STRICT -DEI_RT_PROFILE "$@" -I core -o "$T/proftask_$name" tests/core/prof_task_test.c core/eider_rt.c core/eider_core.c -pthread 2>"$T/log"; then
    echo "FAIL proftask ($name): build"; cat "$T/log"; fail=1; return
  fi
  if EIDER_WORKERS=4 EIDER_PROF="$T/proftask_$name.prof" "$T/proftask_$name" >"$T/out" 2>&1; then
    echo "ok   proftask ($name): $(tail -1 "$T/out")"
  else
    echo "FAIL proftask ($name)"; cat "$T/out"; fail=1
  fi
}

# sanitizer NAME FLAGS...: run under FLAGS if a trivial program builds and runs with them
sanitizer() {
  name=$1; shift
  # UBSan in trap mode needs no runtime and stays in every scope; ASan and TSan are qualification
  case $name in ubsan-trap*) ;; *) [ "${EIDER_SANITIZERS:-1}" = 0 ] && return ;; esac
  printf '#include <setjmp.h>\nstatic jmp_buf j;\nstatic void jump(void) { longjmp(j, 1); }\nint main(void) { if (setjmp(j) == 0) jump(); return 0; }\n' > "$T/probe.c"
  if $CC "$@" -o "$T/probe" "$T/probe.c" -pthread >/dev/null 2>&1 && "$T/probe" >/dev/null 2>&1; then
    run "$name" -O1 -g "$@"
    core "$name" -O1 -g "$@"
    prof "$name" -O1 -g "$@"
    proftask "$name" -O1 -g "$@"
    task "$name" -O1 -g "$@" -DEI_TEST_SANITIZED
    uring "$name" -O1 -g "$@" -DEI_TEST_SANITIZED
    # (ASan's and TSan's runtimes make system calls of their own: no sandbox legs there)
    case $name in ubsan-trap) sandbox "$name" -O1 -g "$@" ;; esac
  else
    note "skip rt ($name): $CC cannot build or run with $*"
  fi
}

run O2 -O2
# the hardening a distribution applies (glibc's checked string and memory functions, stack canaries, stack-clash probes):
# a buffer overrun the sanitizer builds miss in an optimised build still aborts here (docs/design/memory-safety.md, D)
run hardened -O2 -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fstack-clash-protection -DEI_RT_CHECK_INVARIANTS
core hardened -O2 -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fstack-clash-protection -DEI_RT_CHECK_INVARIANTS
run portable -O0 -DEI_RT_PORTABLE
run count-allocs -O0 -DEI_RT_COUNT_ALLOCS
core O2 -O2
# the DNS job's thread slow to publish its result: ec_dns_finish waits for it (hook compiled in only here)
core dns-hook -O2 -DEI_CORE_TEST_HOOKS
prof O2 -O2
proftask O2 -O2
# the ucontext switch is glibc's (musl has no swapcontext): its legs run where the C library has it
printf '#include <ucontext.h>\nint main(void) { ucontext_t a, b; getcontext(&b); if (0) swapcontext(&a, &b); return 0; }\n' > "$T/uc.c"
if $CC -o "$T/uc" "$T/uc.c" >/dev/null 2>&1 && "$T/uc" >/dev/null 2>&1; then ucontext=1; else ucontext=0; note "skip the ucontext legs: the C library has no swapcontext"; fi
[ $ucontext = 1 ] && proftask ucontext -O2 -DEI_TASK_UCONTEXT
uring O2 -O2
[ $ucontext = 1 ] && uring ucontext -O2 -DEI_TASK_UCONTEXT
sandbox O2 -O2
# the same without the kernel's headers, as in a musl sysroot that has none: the numbers the core writes out itself
sandbox no-linux-headers -O2 -DEI_NO_LINUX_HEADERS
if [ "$(uname -s)" = Linux ] && mine ns no-linux-headers; then
  if $CC $STRICT -O2 -DEI_NO_LINUX_HEADERS -o "$T/ns_nolinux" tests/core/ns_test.c core/eider_rt.c core/eider_core.c -pthread 2>"$T/log" && "$T/ns_nolinux" >"$T/out" 2>&1; then
    echo "ok   ns (no-linux-headers): $(tail -1 "$T/out")"
  else echo "FAIL ns (no-linux-headers)"; cat "$T/log" "$T/out" 2>/dev/null | tail -20; fail=1; fi
fi
sandbox hardened -O2 -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fstack-clash-protection
[ $ucontext = 1 ] && sandbox ucontext -O2 -DEI_TASK_UCONTEXT
[ "$(uname -s)" = Linux ] && sandbox_numbers "$(uname -m)" $CC
# the stack of an ended task is discarded before it is published as free (decision C917): the hook widens the window;
# the hooks build also counts slabs and wake-ups (#181: test_slabs, test_spawn_join_local)
task hooks -O2 -DEI_RT_TEST_HOOKS
# the default switch: assembly on x86-64 and AArch64, whatever the C library (#179)
task O2 -O2
[ $ucontext = 1 ] && task ucontext -O2 -DEI_TASK_UCONTEXT
# the same test for the other targets of the assembly switch, with zig's cross compiler when there is one:
# x86-64 with musl runs here (a static binary); AArch64 (glibc and musl) runs under qemu-aarch64 if that is
# installed and is only built otherwise. On an AArch64 or musl machine the legs above are the test.
task_cross() {
  mine task_cross "$@" || return
  tgt=$1; shift
  if ! "$zig" cc -target "$tgt" $STRICT -O2 -o "$T/task_$tgt" tests/core/task_test.c core/eider_rt.c core/eider_core.c -pthread 2>"$T/log"; then
    echo "FAIL task ($tgt): build"; cat "$T/log"; fail=1; return
  fi
  if ! "$zig" cc -target "$tgt" -O2 -S -I core -o "$T/rt_$tgt.s" core/eider_rt.c 2>"$T/log" || ! grep -q 'ei_ctx_switch' "$T/rt_$tgt.s" || grep -q 'swapcontext' "$T/rt_$tgt.s"; then
    echo "FAIL task ($tgt): the runtime does not use the assembly switch"; fail=1; return
  fi
  if [ $# = 0 ]; then echo "ok   task ($tgt): built with the assembly switch, not run (no emulator: ${QEMU_AARCH64:-qemu-aarch64})"; return; fi
  if EI_TEST_RUNNER=$1 EI_TEST_SELF=$T/task_$tgt "$@" "$T/task_$tgt" >"$T/out" 2>&1 &&
     EI_TEST_RUNNER=$1 EI_TEST_SELF=$T/task_$tgt "$@" "$T/task_$tgt" threads >>"$T/out" 2>&1; then
    echo "ok   task ($tgt): $(tail -2 "$T/out" | tr '\n' ' ')"
  else
    echo "FAIL task ($tgt)"; cat "$T/out"; fail=1
  fi
}
zig=
if [ -n "${ZIG:-}" ]; then zig=$ZIG
elif command -v zig >/dev/null 2>&1 && zig version >/dev/null 2>&1; then zig=$(command -v zig)
elif command -v mise >/dev/null 2>&1 && [ -x "$(mise where zig 2>/dev/null)/zig" ]; then zig=$(mise where zig)/zig
fi
# the sandbox test for the same targets: run where the binary runs (x86-64 with musl here; AArch64
# on an AArch64 machine: under qemu-aarch64 there is no seccomp, so it would only show the skips),
# built otherwise; and the numbers of every target's headers
sandbox_cross() {
  tgt=$1; shift
  sandbox_numbers "$tgt" "$zig" cc -target "$tgt"
  mine sandbox_cross "$tgt" "$@" || return
  if ! "$zig" cc -target "$tgt" $STRICT -O2 -o "$T/sandbox_$tgt" tests/core/sandbox_test.c core/eider_rt.c core/eider_core.c -pthread 2>"$T/log"; then
    echo "FAIL sandbox ($tgt): build"; cat "$T/log"; fail=1; return
  fi
  if [ $# = 0 ]; then echo "ok   sandbox ($tgt): built, not run (no machine of that kind here)"; return; fi
  if "$T/sandbox_$tgt" >"$T/out" 2>&1; then
    echo "ok   sandbox ($tgt): $(tail -1 "$T/out")"
  else
    echo "FAIL sandbox ($tgt)"; cat "$T/out"; fail=1
  fi
}
if [ -z "$zig" ]; then
  note "skip task, sandbox (cross: x86_64-linux-musl, aarch64-linux-gnu, aarch64-linux-musl): needs zig (ZIG, PATH, or mise)"
else
  [ "$(uname -m)" = x86_64 ] && task_cross x86_64-linux-musl env
  if [ "$(uname -s)" = Linux ]; then
    if [ "$(uname -m)" = x86_64 ]; then sandbox_cross x86_64-linux-musl run; sandbox_cross aarch64-linux-musl; sandbox_cross aarch64-linux-gnu
    elif [ "$(uname -m)" = aarch64 ]; then sandbox_cross aarch64-linux-musl run; sandbox_cross x86_64-linux-musl
    fi
  fi
  qemu=${QEMU_AARCH64:-qemu-aarch64}
  if [ "$(uname -m)" = aarch64 ]; then
    task_cross aarch64-linux-musl env
  elif command -v "$qemu" >/dev/null 2>&1; then
    task_cross aarch64-linux-musl "$qemu"
    # (the glibc build is dynamic: it runs where QEMU_LD_PREFIX names an AArch64 glibc)
    if [ -n "${QEMU_LD_PREFIX:-}" ]; then task_cross aarch64-linux-gnu "$qemu"; else task_cross aarch64-linux-gnu; fi
  else
    task_cross aarch64-linux-musl
    task_cross aarch64-linux-gnu
  fi
fi
prof count-allocs -O0 -DEI_RT_COUNT_ALLOCS
sanitizer ubsan-trap -fsanitize=undefined -fsanitize-trap=undefined
sanitizer ubsan-trap,portable -fsanitize=undefined -fsanitize-trap=undefined -DEI_RT_PORTABLE
sanitizer asan+ubsan -fsanitize=address,undefined -fno-sanitize-recover=undefined -DEI_RT_CHECK_INVARIANTS
sanitizer tsan -fsanitize=thread
# the task test with the ucontext switch (what AArch64 used before its assembly switch, #179, and the
# other glibc targets still do) under the sanitizers: it found a thread-local used across a park in
# ec_poll_wait on x86-64 (#204)
task_san() {
  name=$1; shift
  [ "${EIDER_SANITIZERS:-1}" = 0 ] && return
  [ $ucontext = 1 ] || return
  printf '#include <setjmp.h>\nstatic jmp_buf j;\nstatic void jump(void) { longjmp(j, 1); }\nint main(void) { if (setjmp(j) == 0) jump(); return 0; }\n' > "$T/probe.c"
  if $CC "$@" -o "$T/probe" "$T/probe.c" -pthread >/dev/null 2>&1 && "$T/probe" >/dev/null 2>&1; then
    task "$name" -O1 -g "$@" -DEI_TASK_UCONTEXT -DEI_TEST_SANITIZED
  else
    note "skip task ($name): $CC cannot build or run with $*"
  fi
}
task_san tsan,ucontext -fsanitize=thread
task_san asan+ubsan,ucontext -fsanitize=address,undefined -fno-sanitize-recover=undefined
# the thread pointer across a park, on the architecture that caches it (#204)
if mine tls_park; then sh tests/core/tls_park.sh || fail=1; fi
side_by_side
