#!/bin/sh
# `eiderc build --target` (docs/site/tooling/cross.md): a program that uses std net, fs, child and
# threads is built as a static executable for x86_64-linux-musl and runs. Usage: sh tests/cross/run.sh <eiderc>
# The musl headers and libraries of the target are the build host's to provide: $EIDER_SYSROOT
# (a sysroot with usr/include and usr/lib) or a clang that finds them itself ($EIDER_CROSS_NOSYSROOT=1).
# Without them the build leg is skipped with the reason (exit 2 when nothing ran), never a pass.
# The build cache keys on the target and on the sysroot, its name and its libc.a (#34): tested with a
# stand-in C compiler that drops the cross flags (no musl needed), and with a changed copy of the sysroot.
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
eiderc=${1:-$root/target/eiderc}
case $eiderc in /*) ;; *) eiderc=$(pwd)/$eiderc ;; esac
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
fail=0
export EIDER_CACHE=off EIDER_ROOT=$root

entries() { find "$1/obj" "$1/bin" -type f 2>/dev/null | wc -l | tr -d ' '; }

# an unsupported target is a usage error (exit 2), before anything is built; no toolchain needed
"$eiderc" build "$here/probe.ei" --target riscv64-linux-musl -o "$work/x" > "$work/err" 2>&1; rc=$?
if [ $rc = 2 ] && grep -q "unsupported target" "$work/err"; then echo "ok   cross: an unsupported target is a usage error"
else echo "FAIL cross: --target riscv64-linux-musl: exit $rc"; head -3 "$work/err"; fail=1; fi
"$eiderc" run "$here/probe.ei" --target x86_64-linux-musl > "$work/err" 2>&1; rc=$?
if [ $rc = 2 ] && grep -q "goes with" "$work/err"; then echo "ok   cross: --target is for build and emit-llvm only"
else echo "FAIL cross: run --target: exit $rc"; head -3 "$work/err"; fail=1; fi

case $(uname -m) in aarch64|arm64) host=aarch64 ;; *) host=x86_64 ;; esac
app=$work/app
mkdir -p "$app/src"
same() { [ "$(cat "$1")" = "$(cat "$2")" ]; }
# ---- the cache keys on the target and the sysroot. `fakecc` is the host's compiler without the cross
# flags, so the cross pipeline (the check, the units, the link) runs here with no musl.
# (`fakeclang` the same for the clang that compiles the IR.)
for f in "fakecc ${CC:-cc}" "fakeclang ${EIDER_LLVM_CC:-clang}"; do
  printf '#!/bin/sh\nn=$#\nwhile [ $n -gt 0 ]; do a=$1; shift; n=$((n - 1))\n  case $a in --target=*|--sysroot=*|-static|-fuse-ld=lld) ;; *) set -- "$@" "$a" ;; esac\ndone\nexec %s "$@"\n' "${f#* }" > "$work/${f%% *}"
  chmod +x "$work/${f%% *}"
done
printf 'import core.sys\nimport std.io\n\nfn main() uses io {\n    io.outln(sys.lit("hello, static world"))\n}\n' > "$app/src/hello.ei"
echo "hello, static world" > "$work/hello.out"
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

if [ "$(uname -s)" != Linux ] || [ "$(uname -m)" != x86_64 ]; then
  echo "skip cross: the x86_64 run needs an x86_64 Linux host"; [ $fail = 0 ] && exit 0; exit 1
fi
if [ -z "${EIDER_SYSROOT:-}" ] && [ "${EIDER_CROSS_NOSYSROOT:-}" != 1 ]; then
  echo "skip cross: set EIDER_SYSROOT to an x86_64 musl sysroot (usr/include, usr/lib) to build and run"; [ $fail = 0 ] && exit 0; exit 1
fi
if ! "$eiderc" build "$here/probe.ei" --target x86_64-linux-musl -o "$work/probe" > "$work/build" 2>&1; then
  echo "FAIL cross: build --target x86_64-linux-musl"; tail -8 "$work/build"; exit 1
fi
if readelf -l "$work/probe" 2>/dev/null | grep -q INTERP || readelf -d "$work/probe" 2>&1 | grep -q NEEDED; then
  echo "FAIL cross: the executable is dynamically linked"; fail=1
elif ! "$work/probe" > "$work/out" 2>&1 || ! cmp -s "$work/out" "$here/probe.out"; then
  echo "FAIL cross: the static executable's output differs from tests/cross/probe.out"; diff "$work/out" "$here/probe.out" | head -5; fail=1
else
  echo "ok   cross: x86_64-linux-musl is a static executable (no interpreter, no NEEDED) that uses net, fs, child and threads"
fi
# the C library's contents are in the key (#34): a sysroot changed in place is not a cache hit.
# (A copy of the sysroot, with one more member in its libc.a.)
if [ -n "${EIDER_SYSROOT:-}" ]; then
  c3=$work/cache3
  cp -R "$EIDER_SYSROOT" "$work/sysroot"
  sb() { EIDER_SYSROOT=$work/sysroot EIDER_CACHE=$c3 "$eiderc" build "$app/src/hello.ei" --target x86_64-linux-musl -o "$work/s-musl" > "$work/build" 2>&1; }
  # (a real file of the copy: never the original's through a symbolic link)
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
[ $fail = 0 ]
