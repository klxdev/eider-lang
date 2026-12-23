#!/bin/sh
# `eiderc build --target` (docs/site/tooling/cross.md). Usage: sh tests/cross/run.sh <eiderc>
#
# Without a C library for another target (any machine with clang):
#   - an unsupported target and `run --target` are usage errors;
#   - `[build] target` in eider.toml is the default target of `build` and `emit-llvm`, `--target`
#     goes before it, `--target host` is this machine, `run` does not read it (#226);
#   - the build cache keys on the target and on the sysroot: a build for the target makes entries of
#     its own beside the host's, and each is a hit the second time (#34). The C compiler here is a
#     stand-in that drops the cross flags, so the whole cross pipeline runs with the host's libc.
# With a musl for the target (#226, the smoke test):
#   - both: math.ei, every libm function in a static executable (#284);
#   - x86_64-linux-musl: a hello-world built through eider.toml's default target, and probe.ei (std
#     net, fs, child and threads), are static ELF executables (no interpreter, no dynamic section)
#     and run; a host build and a target build from one cache are different programs, and a sysroot
#     whose libc.a changed in place is not a cache hit (#34);
#   - aarch64-linux-musl: probe.ei is a static AArch64 executable; it runs on an AArch64 machine or
#     under qemu-aarch64, and is only built otherwise.
# The musl is the build host's to provide: the driver looks under $EIDER_SYSROOT, else on this machine
# (cross.md, "Where the C library is looked for"); $EIDER_SYSROOT_AARCH64 is a sysroot for the AArch64
# leg alone. A leg without one is skipped with the driver's reason, never a pass; with the variable set
# (or EIDER_CROSS_NOSYSROOT=1: clang finds the library itself) a build that fails is a failure.
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
eiderc=${1:-$root/target/eiderc}
case $eiderc in /*) ;; *) eiderc=$(pwd)/$eiderc ;; esac
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
fail=0
export EIDER_CACHE=off EIDER_ROOT=$root

same() { [ "$(cat "$1")" = "$(cat "$2")" ]; }
# static: an ELF executable with no interpreter and no dynamic section
static() { ! readelf -l "$1" 2>/dev/null | grep -q INTERP && readelf -d "$1" 2>&1 | grep -q "no dynamic section"; }
entries() { find "$1/obj" "$1/bin" -type f 2>/dev/null | wc -l | tr -d ' '; }
# why the driver can't build for a target: the line of its message that says what is missing
reason() { sed -n '2,12p' "$1" | grep -v '^    ' | head -1; }

# an unsupported target is a usage error (exit 2), before anything is built; no toolchain needed
"$eiderc" build "$here/probe.ei" --target riscv64-linux-musl -o "$work/x" > "$work/err" 2>&1; rc=$?
if [ $rc = 2 ] && grep -q "unsupported target" "$work/err"; then echo "ok   cross: an unsupported target is a usage error"
else echo "FAIL cross: --target riscv64-linux-musl: exit $rc"; head -3 "$work/err"; fail=1; fi
"$eiderc" run "$here/probe.ei" --target x86_64-linux-musl > "$work/err" 2>&1; rc=$?
if [ $rc = 2 ] && grep -q "goes with" "$work/err"; then echo "ok   cross: --target is for build and emit-llvm only"
else echo "FAIL cross: run --target: exit $rc"; head -3 "$work/err"; fail=1; fi

# ---- eider.toml's default target
case $(uname -m) in aarch64|arm64) host=aarch64; other=x86_64 ;; *) host=x86_64; other=aarch64 ;; esac
app=$work/app
mkdir -p "$app/src"
printf 'import core.sys\n\nfn main() uses io {\n    comptime if sys.ARCH == "aarch64" {\n        print("for aarch64")\n    } else {\n        print("for x86_64")\n    }\n}\n' > "$app/src/arch.ei"
manifest() { printf '[package]\nname = "app"\nversion = "0.1.0"\n\n[build]\ntarget = "%s"\n' "$1" > "$app/eider.toml"; }
arch_of() { "$eiderc" emit-llvm "$app/src/arch.ei" "$@" 2>"$work/err" | grep -o 'for aarch64\|for x86_64' | head -1; }
mok=1
manifest $other-linux-musl
[ "$(arch_of)" = "for $other" ] || { echo "FAIL cross: emit-llvm does not take eider.toml's [build] target ($other-linux-musl)"; head -3 "$work/err"; mok=0; }
[ "$(arch_of --target $host-linux-musl)" = "for $host" ] || { echo "FAIL cross: --target does not go before eider.toml's [build] target"; mok=0; }
[ "$(arch_of --target host)" = "for $host" ] || { echo "FAIL cross: --target host is not this machine"; head -3 "$work/err"; mok=0; }
# `--object` needs only clang: the object is the manifest's target's
if "$eiderc" build "$app/src/arch.ei" --object -o "$work/arch.o" > "$work/err" 2>&1; then
  case "$other:$(od -A n -t x1 -j 18 -N 2 "$work/arch.o" | tr -d ' ')" in aarch64:b700|x86_64:3e00) ;; *) echo "FAIL cross: build --object did not build for eider.toml's [build] target"; mok=0 ;; esac
else echo "FAIL cross: build --object with a [build] target:"; head -3 "$work/err"; mok=0; fi
# `run` builds for this machine whatever the manifest says
out=$("$eiderc" run "$app/src/arch.ei" 2>"$work/err"); rc=$?
[ $rc = 0 ] && [ "$out" = "for $host" ] || { echo "FAIL cross: run with a [build] target in eider.toml: exit $rc, '$out'"; head -3 "$work/err"; mok=0; }
manifest riscv64-linux-musl
"$eiderc" build "$app/src/arch.ei" -o "$work/x" > "$work/err" 2>&1; rc=$?
[ $rc = 2 ] && grep -q 'eider.toml: unsupported `\[build\] target`' "$work/err" || { echo "FAIL cross: an unsupported [build] target should be a usage error naming eider.toml: exit $rc"; head -3 "$work/err"; mok=0; }
"$eiderc" check "$app/src/arch.ei" > "$work/err" 2>&1 || { echo "FAIL cross: check reads [build] target"; head -3 "$work/err"; mok=0; }
manifest host
[ "$(arch_of)" = "for $host" ] || { echo "FAIL cross: [build] target = \"host\" is not this machine"; mok=0; }
if [ $mok = 1 ]; then echo "ok   cross: [build] target in eider.toml is the default of build and emit-llvm; --target and --target host go before it; run and check do not read it"; else fail=1; fi

# ---- the cache keys on the target and the sysroot. `fakecc` is the host's compiler without the cross
# flags, so the cross pipeline (the check, the units, the link) runs here with no musl; it defines
# EI_CROSS_PROBE_ANY_LIBC, with which the driver's test program accepts the host's C library.
# (`fakeclang` the same for the clang that compiles the IR.)
for f in "fakecc ${CC:-cc}" "fakeclang ${EIDER_LLVM_CC:-clang}"; do
  printf '#!/bin/sh\nn=$#\nwhile [ $n -gt 0 ]; do a=$1; shift; n=$((n - 1))\n  case $a in --target=*|--sysroot=*|-static|-fuse-ld=lld) ;; *) set -- "$@" "$a" ;; esac\ndone\nexec %s -DEI_CROSS_PROBE_ANY_LIBC "$@"\n' "${f#* }" > "$work/${f%% *}"
  chmod +x "$work/${f%% *}"
done
printf 'import core.sys\nimport std.io\n\nfn main() uses io {\n    io.outln(sys.lit("hello, static world"))\n}\n' > "$app/src/hello.ei"
echo "hello, static world" > "$work/hello.out"
rm -f "$app/eider.toml"
cache=$work/cache
kb() { EIDER_CACHE=$cache "$eiderc" build "$app/src/hello.ei" "$@" > "$work/err" 2>&1; }
kok=1
kb -o "$work/h-host" || { echo "FAIL cross: a host build with a cache:"; tail -3 "$work/err"; kok=0; }
n1=$(entries "$cache")
CC=$work/fakecc EIDER_LLVM_CC=$work/fakeclang kb --target $host-linux-musl -o "$work/h-t1" || { echo "FAIL cross: the cross pipeline with the stand-in compiler:"; tail -5 "$work/err"; kok=0; }
n2=$(entries "$cache")
CC=$work/fakecc EIDER_LLVM_CC=$work/fakeclang kb --target $host-linux-musl -o "$work/h-t1" && kb -o "$work/h-host"
n3=$(entries "$cache")
CC=$work/fakecc EIDER_LLVM_CC=$work/fakeclang EIDER_SYSROOT=$work/no-such-sysroot kb --target $host-linux-musl -o "$work/h-t2"
n4=$(entries "$cache")
if [ $kok = 1 ]; then
  # the units of the program, the C core's two and the linked program are all the target's own
  [ "$n2" -ge $((n1 + 4)) ] || { echo "FAIL cross: a build for a target used the host's cache entries ($n1 entries, then $n2)"; kok=0; }
  [ "$n3" = "$n2" ] || { echo "FAIL cross: the second builds for the target and the host were not cache hits ($n2 entries, then $n3)"; kok=0; }
  [ "$n4" -gt "$n3" ] || { echo "FAIL cross: another EIDER_SYSROOT used the same cache entries"; kok=0; }
  "$work/h-host" > "$work/o1" 2>&1 && same "$work/o1" "$work/hello.out" && "$work/h-t1" > "$work/o2" 2>&1 && same "$work/o2" "$work/hello.out" || { echo "FAIL cross: the programs built through the cache do not run"; kok=0; }
fi
if [ $kok = 1 ]; then echo "ok   cross: the cache keys on the target and the sysroot (host $n1 entries, with the target $n2, rebuilt $n3, another sysroot $n4)"; else fail=1; fi

# ---- with a musl for the target
# try <triple> <out> <source> [options]: 0 built, 1 failed, 2 this machine has no C library for it
try() {
  tgt=$1; out=$2; shift 2
  "$eiderc" build "$@" -o "$out" > "$work/build" 2>&1; rc=$?
  [ $rc = 0 ] && return 0
  if [ $rc = 1 ] && grep -q "can't build a program for $tgt" "$work/build" && [ $must = 0 ]; then return 2; fi
  return 1
}

if [ "$(uname -s)" != Linux ]; then
  echo "skip cross (x86_64-linux-musl, aarch64-linux-musl): the static Linux builds are tested on Linux"; [ $fail = 0 ] && exit 0; exit 1
fi

must=0
if [ -n "${EIDER_SYSROOT:-}" ] || [ "${EIDER_CROSS_NOSYSROOT:-}" = 1 ]; then must=1; fi
if [ "$(uname -m)" != x86_64 ]; then
  echo "skip cross (x86_64-linux-musl): the run needs an x86_64 machine"
else
  manifest x86_64-linux-musl
  try x86_64-linux-musl "$work/hello" "$app/src/hello.ei"; rc=$?
  if [ $rc = 2 ]; then
    echo "skip cross (x86_64-linux-musl): $(reason "$work/build") (EIDER_SYSROOT names a musl sysroot)"
  elif [ $rc != 0 ]; then
    echo "FAIL cross: build for x86_64-linux-musl (eider.toml's [build] target)"; tail -8 "$work/build"; fail=1
  else
    if ! static "$work/hello"; then echo "FAIL cross: hello for x86_64-linux-musl is not a static executable"; fail=1
    elif ! "$work/hello" > "$work/out" 2>&1 || ! same "$work/out" "$work/hello.out"; then echo "FAIL cross: the static hello does not run"; head -3 "$work/out"; fail=1
    else echo "ok   cross: hello-world for x86_64-linux-musl (eider.toml's default target) is a static executable (no interpreter, no dynamic section) and runs"; fi
    if ! try x86_64-linux-musl "$work/probe" "$here/probe.ei" --target x86_64-linux-musl; then
      echo "FAIL cross: build --target x86_64-linux-musl"; tail -8 "$work/build"; fail=1
    elif ! static "$work/probe"; then
      echo "FAIL cross: the executable is dynamically linked"; fail=1
    elif ! "$work/probe" > "$work/out" 2>&1 || ! same "$work/out" "$here/probe.out"; then
      echo "FAIL cross: the static executable's output differs from tests/cross/probe.out"; head -5 "$work/out"; fail=1
    else
      echo "ok   cross: x86_64-linux-musl is a static executable (no interpreter, no dynamic section) that uses net, fs, child and threads"
    fi
    # std.math's functions come from the target's libm (#284: a static link found none, and gave NaN)
    if ! try x86_64-linux-musl "$work/math" "$here/math.ei" --target x86_64-linux-musl; then
      echo "FAIL cross: build math.ei --target x86_64-linux-musl"; tail -8 "$work/build"; fail=1
    elif ! "$work/math" > "$work/out" 2>&1 || ! same "$work/out" "$here/math.out"; then
      echo "FAIL cross: libm in a static executable:"; head -5 "$work/out"; fail=1
    else
      echo "ok   cross: every libm function gives its value in a static x86_64-linux-musl executable"
    fi
    # the C library's contents are in the key (#34): a sysroot changed in place is not a cache hit.
    # (A copy of the sysroot, with one more member in its libc.a.)
    if [ -n "${EIDER_SYSROOT:-}" ]; then
      c3=$work/cache3
      cp -RL "$EIDER_SYSROOT" "$work/sysroot"
      sb() { EIDER_SYSROOT=$work/sysroot EIDER_CACHE=$c3 "$eiderc" build "$app/src/hello.ei" --target x86_64-linux-musl -o "$work/s-musl" > "$work/build" 2>&1; }
      # (the copy follows symbolic links, so its libc.a is a file of its own: never the original's)
      libc=$(find "$work/sysroot" -name libc.a -type f | head -1)
      printf 'int eider_cross_test_member;\n' > "$work/member.c"
      if [ -z "$libc" ]; then
        echo "skip cross (the cache and a changed sysroot): the sysroot's libc.a is behind a symbolic link"
      elif sb && s1=$(entries "$c3") && sb && [ "$(entries "$c3")" = "$s1" ] &&
         ${EIDER_LLVM_CC:-clang} --target=x86_64-linux-musl -c -o "$work/member.o" "$work/member.c" && ar r "$libc" "$work/member.o" 2>/dev/null &&
         sb && [ "$(entries "$c3")" -gt "$s1" ] && "$work/s-musl" > /dev/null; then
        echo "ok   cross: a sysroot whose libc.a changed in place is not a cache hit"
      else
        echo "FAIL cross: the cache and a sysroot whose libc.a changed in place ($s1 entries, then $(entries "$c3"))"; tail -5 "$work/build"; fail=1
      fi
    fi
    # one cache, two programs: the host's (dynamic) and the target's (static)
    c2=$work/cache2
    rm -f "$app/eider.toml"
    if EIDER_CACHE=$c2 "$eiderc" build "$app/src/hello.ei" -o "$work/c-host" > "$work/build" 2>&1 &&
       EIDER_CACHE=$c2 "$eiderc" build "$app/src/hello.ei" --target x86_64-linux-musl -o "$work/c-musl" > "$work/build" 2>&1 &&
       EIDER_CACHE=$c2 "$eiderc" build "$app/src/hello.ei" -o "$work/c-host2" > "$work/build" 2>&1 &&
       static "$work/c-musl" && [ "$(cksum < "$work/c-host")" = "$(cksum < "$work/c-host2")" ] && [ "$(cksum < "$work/c-host")" != "$(cksum < "$work/c-musl")" ] && "$work/c-musl" > /dev/null; then
      echo "ok   cross: a host build and a musl build from one cache are different programs"
    else
      echo "FAIL cross: a host build and a musl build from one cache"; tail -5 "$work/build"; fail=1
    fi
  fi
fi

# AArch64: built wherever there is a musl for it, run where an AArch64 program runs
must=0
if [ -n "${EIDER_SYSROOT_AARCH64:-}" ]; then must=1; EIDER_SYSROOT=$EIDER_SYSROOT_AARCH64; export EIDER_SYSROOT; fi
rm -f "$app/eider.toml"
try aarch64-linux-musl "$work/probe-a64" "$here/probe.ei" --target aarch64-linux-musl; rc=$?
if [ $rc = 2 ]; then
  echo "skip cross (aarch64-linux-musl): $(reason "$work/build") (EIDER_SYSROOT_AARCH64 names a musl sysroot)"
elif [ $rc != 0 ]; then
  echo "FAIL cross: build --target aarch64-linux-musl"; tail -8 "$work/build"; fail=1
elif ! static "$work/probe-a64" || ! readelf -h "$work/probe-a64" | grep -q 'Machine:.*AArch64'; then
  echo "FAIL cross: the aarch64-linux-musl executable is not a static AArch64 executable"; fail=1
else
  runner=
  case $(uname -m) in aarch64|arm64) runner=env ;; *) command -v qemu-aarch64 >/dev/null 2>&1 && runner=qemu-aarch64 ;; esac
  if [ -z "$runner" ]; then
    echo "ok   cross: aarch64-linux-musl is a static AArch64 executable (built, not run: this is not an AArch64 machine and there is no qemu-aarch64)"
  elif $runner "$work/probe-a64" > "$work/out" 2>&1 && same "$work/out" "$here/probe.out"; then
    echo "ok   cross: aarch64-linux-musl is a static AArch64 executable that uses net, fs, child and threads (run with $runner)"
  else
    echo "FAIL cross: the aarch64-linux-musl executable's output differs from tests/cross/probe.out"; head -5 "$work/out"; fail=1
  fi
  if ! try aarch64-linux-musl "$work/math-a64" "$here/math.ei" --target aarch64-linux-musl; then
    echo "FAIL cross: build math.ei --target aarch64-linux-musl"; tail -8 "$work/build"; fail=1
  elif [ -z "$runner" ]; then
    echo "ok   cross: math.ei builds for aarch64-linux-musl (not run, as above)"
  elif $runner "$work/math-a64" > "$work/out" 2>&1 && same "$work/out" "$here/math.out"; then
    echo "ok   cross: every libm function gives its value in a static aarch64-linux-musl executable"
  else
    echo "FAIL cross: libm in a static aarch64-linux-musl executable:"; head -5 "$work/out"; fail=1
  fi
fi
[ $fail = 0 ]
