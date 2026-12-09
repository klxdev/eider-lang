#!/bin/sh
# The program manifest (docs/compiler.md, "C8.118: the program manifest"; compiler/manifest.ei,
# compiler/track.ei). Usage: sh tests/manifest/run.sh <eiderc>
#
# A build leaves a manifest in the cache (man/); the next build with the same inputs is served
# from it without loading, checking or emitting. Every command here is run twice from the same
# directory, with the same environment: with the manifest (cache $C), and as the reference with
# EIDER_MANIFEST=0 into a cache of its own ($R), which is the build as it was before C8.118. The
# two must agree in exit code, stdout, stderr and the bytes of the program they write. Besides,
# each case says whether the first had to be a hit (no manifest written: a full build that
# succeeds always writes one, and a rename gives the file a new inode) or a miss.
#
#   hits:     an unchanged program; another -o; a source touched but not changed; -j, EIDER_JOBS,
#             TMPDIR; `test --filter`; `run` with other arguments; `run --release` after `build`,
#             `build --no-opt` after `run`; a cache whose objects are gone but whose program is there
#   misses:   an edit to the entry file, to a module beside it, to a std module, to an embedded
#             file, to a file of an embedded directory, a file added to that directory; an edit to
#             eider.toml; a new eider.toml above a file that was in no package; a .vendor copy that
#             now shadows the store's package; a symbolic link that now leads elsewhere; a deleted
#             module; another working directory; each option (--no-opt, -g, --profile, --sandbox,
#             --test, -l, run, run --release, test); each variable (EIDER_ROOT, EIDER_HOME, HOME,
#             EIDER_CFLAGS, CC, EIDER_LLVM_CC, EIDER_LLVM_UNITS, LIBRARY_PATH, CPATH, C_INCLUDE_PATH;
#             EIDER_LLVM_LTO, EIDER_LLVM_FLOAT, EIDER_SYSROOT and EIDER_CRYPTO are compared, a miss
#             only where they change the build); a rebuilt C library
#   the same output: errors (a type error, a missing file) with a manifest present; a program the
#             lints would warn about (a build prints no warnings, with or without a manifest)
#   damage:   a manifest cut short, emptied, with a byte changed, with text added, replaced by
#             another program's: a full build, and a good manifest again
#   the cache: the linked program removed (a full build), `cache size` counts man/, `cache trim`
#             and `cache clean` remove manifests, EIDER_CACHE=off and EIDER_MANIFEST=0 write none,
#             eight builds at once into an empty cache
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
eiderc=${1:-$root/target/eiderc}
case $eiderc in /*) ;; *) eiderc=$(pwd)/$eiderc ;; esac
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
fail=0
nok=0

# a toolchain of our own, so that a std module can be edited
tc=$work/tc
mkdir -p "$tc" "$work/home"
cp -R "$root/core" "$root/std" "$root/VERSION" "$tc/"
printf 'pub fn word() -> str { "one" }\n' > "$tc/std/mtest.ei"
unset EIDER_CFLAGS EIDER_MANIFEST EIDER_LLVM_UNITS EIDER_LLVM_LTO EIDER_LLVM_FLOAT EIDER_LLVM_CC EIDER_SYSROOT EIDER_CRYPTO EIDER_JOBS EIDER_CACHE_MAX EIDER_TOOLCHAIN LIBRARY_PATH CPATH C_INCLUDE_PATH
export EIDER_ROOT=$tc HOME=$work/home EIDER_HOME=$work/home/.eider
C=$work/cache
R=$work/ref

same() { [ "$(cksum < "$1")" = "$(cksum < "$2")" ]; }
# the manifests in cache $1 (default $C), with their inodes
man() { find "${1:-$C}/man" -type f -exec ls -i {} + 2>/dev/null | sort; }
nman() { find "${1:-$C}/man" -type f 2>/dev/null | wc -l | tr -d ' '; }

# both <dir> <eiderc args...>: the command in <dir> with the manifest and as the reference; $ENVS
# (NAME=value words) is the environment of both. Sets `agree` (the two gave the same exit code,
# stdout, stderr and program `prog`) and `hit` (the first wrote no manifest).
ENVS=
both() {
  d=$1; shift
  rm -f "$d/prog" "$work/m.bin" "$work/r.bin"
  before=$(man)
  (cd "$d" && env $ENVS EIDER_CACHE="$C" "$eiderc" "$@" > "$work/m.out" 2> "$work/m.err"; echo $? > "$work/m.rc")
  after=$(man)
  [ -f "$d/prog" ] && mv "$d/prog" "$work/m.bin"
  (cd "$d" && env $ENVS EIDER_CACHE="$R" EIDER_MANIFEST=0 "$eiderc" "$@" > "$work/r.out" 2> "$work/r.err"; echo $? > "$work/r.rc")
  [ -f "$d/prog" ] && mv "$d/prog" "$work/r.bin"
  agree=1
  same "$work/m.rc" "$work/r.rc" && same "$work/m.out" "$work/r.out" && same "$work/m.err" "$work/r.err" || agree=0
  if [ -f "$work/m.bin" ] || [ -f "$work/r.bin" ]; then
    [ -f "$work/m.bin" ] && [ -f "$work/r.bin" ] && same "$work/m.bin" "$work/r.bin" || agree=0
  fi
  if [ "$before" = "$after" ]; then hit=1; else hit=0; fi
}
# ck <hit|miss|any> <what>: the last `both` agreed with its reference and was that
ck() {
  bad=
  [ $agree = 1 ] || bad="differs from the full build (exit $(cat "$work/m.rc") and $(cat "$work/r.rc"): $(head -2 "$work/m.err" | tr '\n' ' ') / $(head -2 "$work/r.err" | tr '\n' ' '))"
  case $1 in
    hit) [ $hit = 1 ] || bad="$bad should be served from the manifest, and was built" ;;
    miss) [ $hit = 0 ] || bad="$bad should be built, and no manifest was written" ;;
  esac
  if [ -n "$bad" ]; then echo "FAIL manifest: $2: $bad"; fail=1; else nok=$((nok + 1)); fi
}
# ran <text> <what>: the program the manifest build made prints <text> first
ran() {
  got=$("$work/m.bin" 2>&1 | head -1)
  [ "$got" = "$1" ] || { echo "FAIL manifest: $2: the program prints '$got', not '$1'"; fail=1; }
}
# ok <what>: an ok line while nothing has failed
ok() { [ $fail != 0 ] || echo "ok   manifest: $1"; }

# ---- a program of a few files, in no package
p=$work/p
mkdir -p "$p/data"
cat > "$p/main.ei" <<'EOF'
import util
import std.mtest

const Q: str = comptime embed("data/q.txt")

fn main() uses io {
    print(util.name())
    print(mtest.word())
    print(Q)
}
EOF
printf 'pub fn name() -> str { "util one" }\n' > "$p/util.ei"
printf 'select 1\n' > "$p/data/q.txt"

both "$p" build main.ei -o prog; ck miss "the first build"; ran "util one" "the first build"
[ "$(nman)" = 1 ] || { echo "FAIL manifest: the first build should leave 1 manifest, not $(nman)"; fail=1; }
both "$p" build main.ei -o prog; ck hit "an unchanged program"; ran "util one" "an unchanged program"
both "$p" build main.ei -o prog -j 1; ck hit "-j"
ENVS="EIDER_JOBS=1 TMPDIR=$work"; both "$p" build main.ei -o prog; ck hit "EIDER_JOBS and TMPDIR"; ENVS=
(cd "$p" && EIDER_CACHE="$C" "$eiderc" build main.ei -o other/deep/prog2) && same "$p/other/deep/prog2" "$work/m.bin" || { echo "FAIL manifest: a hit with another -o"; fail=1; }
touch "$p/main.ei" "$p/util.ei"
both "$p" build main.ei -o prog; ck hit "sources touched, not changed"
ok "an unchanged program is served from the manifest (also with -j, EIDER_JOBS, TMPDIR, another -o, touched sources)"

# ---- every kind of input
printf 'select 2\n' > "$p/data/q.txt"
both "$p" build main.ei -o prog; ck miss "an embedded file changed"
[ "$("$work/m.bin" | sed -n 3p)" = "select 2" ] || { echo "FAIL manifest: the embedded file's new text is not in the program"; fail=1; }
both "$p" build main.ei -o prog; ck hit "after the embedded file's rebuild"
printf 'pub fn name() -> str { "util two" }\n' > "$p/util.ei"
both "$p" build main.ei -o prog; ck miss "an imported module changed"; ran "util two" "an imported module changed"
printf 'pub fn word() -> str { "two" }\n' > "$tc/std/mtest.ei"
both "$p" build main.ei -o prog; ck miss "a std module changed"
[ "$("$work/m.bin" | sed -n 2p)" = "two" ] || { echo "FAIL manifest: the std module's new text is not in the program"; fail=1; }
sed 's/print(Q)/print(Q)\n    print("more")/' "$p/main.ei" > "$p/main.new" && mv "$p/main.new" "$p/main.ei"
both "$p" build main.ei -o prog; ck miss "the entry file changed"
"$work/m.bin" | grep -qx more || { echo "FAIL manifest: the entry file's new text is not in the program"; fail=1; }
both "$p" build main.ei -o prog; ck hit "after those rebuilds"
# an edit that keeps the length
printf 'pub fn name() -> str { "util 2wo" }\n' > "$p/util.ei"
both "$p" build main.ei -o prog; ck miss "an edit of the same length"; ran "util 2wo" "an edit of the same length"
ok "an edit to the entry file, a module beside it, a std module or an embedded file is a full build"

# an embedded directory: a file changed, a file added
mkdir -p "$p/assets/sub"
printf 'a' > "$p/assets/a.txt"; printf 'bb' > "$p/assets/sub/b.txt"
printf 'const A: List[u8] = comptime embed_dir("assets")\n\nfn main() uses io {\n    print(A.len())\n}\n' > "$p/dir.ei"
both "$p" build dir.ei -o prog; ck miss "embed_dir, the first build"; l1=$("$work/m.bin")
both "$p" build dir.ei -o prog; ck hit "embed_dir, unchanged"
printf 'cc' > "$p/assets/sub/b.txt"
both "$p" build dir.ei -o prog; ck miss "embed_dir, a file changed"
printf 'new' > "$p/assets/sub/c.txt"
both "$p" build dir.ei -o prog; ck miss "embed_dir, a file added"; l2=$("$work/m.bin")
[ "$l1" != "$l2" ] || { echo "FAIL manifest: embed_dir: the added file is not in the program"; fail=1; }
rm "$p/assets/a.txt"
both "$p" build dir.ei -o prog; ck miss "embed_dir, a file removed"
both "$p" build dir.ei -o prog; ck hit "embed_dir, after the rebuilds"
ok "an embedded directory: a file changed, added or removed is a full build"

# a new eider.toml above a file that was in no package: `import util` is then not a module of it
both "$p" build main.ei -o prog; ck hit "before the new eider.toml"
printf '[package]\nname = "app"\nversion = "0.1.0"\nmain = "main.ei"\n' > "$p/eider.toml"
both "$p" build main.ei -o prog; ck any "a new eider.toml above the file"
[ "$(cat "$work/m.rc")" != 0 ] || { echo "FAIL manifest: a new eider.toml above the file should change what the imports mean (the full build fails), and the build passed"; fail=1; }
rm "$p/eider.toml"
both "$p" build main.ei -o prog; ck hit "the eider.toml removed again"
mkdir -p "$work/up/in/src"
printf 'fn main() uses io {\n    print("deep")\n}\n' > "$work/up/in/src/deep.ei"
both "$work/up/in" build src/deep.ei -o prog; ck miss "a file in no package"
both "$work/up/in" build src/deep.ei -o prog; ck hit "a file in no package, unchanged"
printf '[package]\nname = "up"\nversion = "0.1.0"\nmain = "in/src/deep.ei"\nsandbox = true\n' > "$work/up/eider.toml"
both "$work/up/in" build src/deep.ei -o prog; ck miss "a new eider.toml two directories above"
ok "a new eider.toml above a source is seen (the probes that found nothing are recorded)"

# a package: eider.toml is an input
q=$work/q
mkdir -p "$q"
printf '[package]\nname = "app"\nversion = "0.1.0"\nmain = "main.ei"\n' > "$q/eider.toml"
printf 'import app.lib\n\nfn main() uses io {\n    print(lib.name())\n}\n' > "$q/main.ei"
printf 'pub fn name() -> str { "lib one" }\n' > "$q/lib.ei"
both "$q" build main.ei -o prog; ck miss "a package, the first build"; ran "lib one" "a package"
both "$q" build main.ei -o prog; ck hit "a package, unchanged"
printf '\n[lints]\nescape_copy = "allow"\n' >> "$q/eider.toml"
both "$q" build main.ei -o prog; ck miss "eider.toml changed"
both "$q" build main.ei -o prog; ck hit "a package, after eider.toml's rebuild"
ok "an edit to eider.toml is a full build"
# the toolchain the package asks for is a line of eider.toml: a floor raised above this
# toolchain is refused (E0811), not served from the manifest of the build that accepted it
printf '[package]\nname = "app"\nversion = "0.1.0"\nmain = "main.ei"\neider = ">=0.1.0"\n' > "$q/eider.toml"
both "$q" build main.ei -o prog; ck miss "a patch floor this toolchain meets"
both "$q" build main.ei -o prog; ck hit "the patch floor, unchanged"
printf '[package]\nname = "app"\nversion = "0.1.0"\nmain = "main.ei"\neider = ">=99.0.1"\n' > "$q/eider.toml"
both "$q" build main.ei -o prog; ck any "the patch floor raised above this toolchain"
{ [ "$(cat "$work/m.rc")" != 0 ] && grep -q 'E0811' "$work/m.err"; } || { echo "FAIL manifest: a floor raised above this toolchain should be E0811, and the build gave exit $(cat "$work/m.rc"): $(head -1 "$work/m.err")"; fail=1; }
printf '[package]\nname = "app"\nversion = "0.1.0"\nmain = "main.ei"\neider = ">=0.1.0"\n' > "$q/eider.toml"
both "$q" build main.ei -o prog; ck hit "the patch floor as it was"
ok "a changed \`eider\` floor is a changed eider.toml: E0811 when this toolchain is below it"

# a git dependency: the store's copy, until a .vendor copy shadows it; eider.lock is an input
v=$work/v
h=00112233445566ffeeddccbbaa99887766554433221100ffeeddccbbaa998877
st=$EIDER_HOME/pkg/dep-00112233445566ff
mkdir -p "$v" "$st"
printf '[package]\nname = "app"\nversion = "0.1.0"\nmain = "main.ei"\n\n[deps.dep]\ngit = "file:///nonexistent/dep"\nversion = "1.0.0"\n' > "$v/eider.toml"
printf '# eider.lock: written by `eider-pkg`. Do not edit.\nversion = 1\n\n[[package]]\nname = "dep"\nversion = "1.0.0"\nsource = "git+file:///nonexistent/dep#0123456789abcdef0123456789abcdef01234567"\nhash = "sha256-%s"\ndeps = []\ngrants = []\n' $h > "$v/eider.lock"
printf 'import dep\n\nfn main() uses io {\n    print(dep.where())\n}\n' > "$v/main.ei"
printf '[package]\nname = "dep"\nversion = "1.0.0"\nmain = "dep.ei"\n' > "$st/eider.toml"
printf 'pub fn where() -> str { "the store" }\n' > "$st/dep.ei"
both "$v" build main.ei -o prog; ck miss "a git dependency, the first build"; ran "the store" "a git dependency"
both "$v" build main.ei -o prog; ck hit "a git dependency, unchanged"
mkdir -p "$v/.vendor/dep"
printf '[package]\nname = "dep"\nversion = "1.0.0"\nmain = "dep.ei"\n' > "$v/.vendor/dep/eider.toml"
printf 'pub fn where() -> str { "vendored" }\n' > "$v/.vendor/dep/dep.ei"
both "$v" build main.ei -o prog; ck miss "a .vendor copy that shadows the store's"; ran "vendored" "a .vendor copy that shadows the store's"
both "$v" build main.ei -o prog; ck hit "the vendored dependency, unchanged"
printf '\n# a comment\n' >> "$v/eider.lock"
both "$v" build main.ei -o prog; ck miss "eider.lock changed"
ENVS="EIDER_HOME=$work/nohome"; both "$v" build main.ei -o prog; ck miss "EIDER_HOME"; ENVS=
ok "a module that now shadows another (a .vendor copy before the store's) is seen; eider.lock and EIDER_HOME are inputs"

# a symbolic link that now leads elsewhere
ln=$work/ln
mkdir -p "$ln/one" "$ln/two"
for w in one two; do
  printf 'import helper\n\nfn main() uses io {\n    print(helper.name())\n}\n' > "$ln/$w/m.ei"
  printf 'pub fn name() -> str { "%s" }\n' $w > "$ln/$w/helper.ei"
done
ln -s one "$ln/cur"
both "$ln" build cur/m.ei -o prog; ck miss "through a symbolic link"; ran "one" "through a symbolic link"
both "$ln" build cur/m.ei -o prog; ck hit "through a symbolic link, unchanged"
rm "$ln/cur" && ln -s two "$ln/cur"
both "$ln" build cur/m.ei -o prog; ck miss "the link leads elsewhere"; ran "two" "the link leads elsewhere"
# the same command in another directory is another program
mkdir -p "$work/p2" && cp -R "$p/main.ei" "$p/data" "$work/p2/" && printf 'pub fn name() -> str { "the other directory" }\n' > "$work/p2/util.ei"
both "$p" build main.ei -o prog; ck hit "before the other directory"
both "$work/p2" build main.ei -o prog; ck miss "another working directory"; ran "the other directory" "another working directory"
ok "a symbolic link that leads elsewhere, and the same command in another directory, are other programs"

# ---- options: each has a manifest of its own, and a build with it is that build
printf 'import std.env\nimport std.io\n\nfn main() uses io {\n    let a = env.args()\n    for i in 1..a.len() { io.outln(a[i]) }\n    print(1.5 + (a.len() as f64))\n    env.exit(3)\n}\n\ntest "adds" {\n    assert(1 + 1 == 2)\n}\n\ntest "more: adds" {\n    assert(2 + 2 == 4)\n}\n' > "$p/args.ei"
both "$p" build args.ei -o prog; ck miss "args.ei, the first build"
for o in --no-opt -g --profile --sandbox --test "-l m"; do
  both "$p" build args.ei -o prog $o; ck miss "build $o, the first time"
  both "$p" build args.ei -o prog $o; ck hit "build $o, unchanged"
done
both "$p" build args.ei -o prog; ck hit "the plain build after the options'"
ok "each option (--no-opt, -g, --profile, --sandbox, --test, -l) is a build of its own, then a hit"

# run and test: `run` is `build --no-opt`'s program, `run --release` is `build`'s
both "$p" run args.ei a "b c"; ck hit "run after build --no-opt"
[ "$(cat "$work/m.rc")" = 3 ] && [ "$(sed -n 2p "$work/m.out")" = "b c" ] || { echo "FAIL manifest: run from the manifest: exit $(cat "$work/m.rc"), $(cat "$work/m.out")"; fail=1; }
both "$p" run args.ei -- -x --release; ck hit "run with other arguments"
both "$p" run --release args.ei z; ck hit "run --release after build"
printf 'fn main() uses io {\n    print("run first")\n}\n' > "$p/r.ei"
both "$p" run r.ei; ck miss "run, the first time"
both "$p" run r.ei; ck hit "run, unchanged"
[ "$(cat "$work/m.out")" = "run first" ] || { echo "FAIL manifest: run from the manifest prints '$(cat "$work/m.out")'"; fail=1; }
both "$p" build --no-opt r.ei -o prog; ck hit "build --no-opt after run"
both "$p" build r.ei -o prog; ck miss "build after run (another optimization level)"
both "$p" test args.ei; ck miss "test, the first time"
both "$p" test args.ei; ck hit "test, unchanged"
both "$p" test args.ei --filter more; ck hit "test --filter"
grep -q "more: adds" "$work/m.out" || grep -q "more: adds" "$work/m.err" || { echo "FAIL manifest: test --filter from the manifest did not run the test: $(cat "$work/m.out" "$work/m.err" | head -3)"; fail=1; }
both "$p" test args.ei --strict; ck hit "test --strict"
# a module with no `main`: `test` builds it, `build --test` does not
printf 'pub fn two() -> i32 { 2 }\n\ntest "two" {\n    assert(two() == 2)\n}\n' > "$p/nomain.ei"
both "$p" test nomain.ei; ck miss "test of a module with no main"
both "$p" test nomain.ei; ck hit "test of a module with no main, unchanged"
both "$p" build --test nomain.ei -o prog; ck any "build --test of a module with no main"
[ "$(cat "$work/m.rc")" = 1 ] || { echo "FAIL manifest: build --test of a module with no main should fail as the full build does, not exit $(cat "$work/m.rc")"; fail=1; }
ok "run and test: served from the manifest, with the program's arguments, exit code and test options; run shares build --no-opt's program"

# ---- the environment
printf '#!/bin/sh\nif [ "$1" = --version ]; then echo "a wrapped compiler"; fi\nexec cc "$@"\n' > "$work/cc2"
printf '#!/bin/sh\nif [ "$1" = --version ]; then echo "a wrapped clang"; fi\nexec clang "$@"\n' > "$work/clang2"
chmod +x "$work/cc2" "$work/clang2"
cp -R "$tc" "$work/tc2" && printf 'pub fn word() -> str { "another toolchain" }\n' > "$work/tc2/std/mtest.ei"
both "$p" build main.ei -o prog; ck hit "before the variables"
for e in "EIDER_ROOT=$work/tc2" "HOME=$work/home2" "EIDER_HOME=$work/home3" "EIDER_CFLAGS=-DEI_RT_COUNT_ALLOCS" "CC=$work/cc2" "EIDER_LLVM_CC=$work/clang2" "EIDER_LLVM_UNITS=0" "LIBRARY_PATH=$work" "CPATH=$work" "C_INCLUDE_PATH=$work"; do
  ENVS=$e; both "$p" build main.ei -o prog; ck miss "${e%%=*}, the first build"
  both "$p" build main.ei -o prog; ck hit "${e%%=*}, unchanged"
  ENVS=; both "$p" build main.ei -o prog; ck any "without ${e%%=*} again"
done
ENVS="EIDER_ROOT=$work/tc2"; both "$p" build main.ei -o prog
[ "$("$work/m.bin" | sed -n 2p)" = "another toolchain" ] || { echo "FAIL manifest: EIDER_ROOT: the other toolchain's std is not in the program"; fail=1; }
ENVS="EIDER_CFLAGS=-DEI_RT_COUNT_ALLOCS"; both "$p" build main.ei -o prog
"$work/m.bin" 2>&1 | grep -q '^eider: outstanding allocations' || { echo "FAIL manifest: EIDER_CFLAGS: the counting runtime is not in the program"; fail=1; }
ENVS=
# these change the build only on some machines (lld, clang 23) or for some programs: compared
for e in "EIDER_LLVM_LTO=0" "EIDER_LLVM_FLOAT=hex" "EIDER_LLVM_FLOAT=f0x" "EIDER_SYSROOT=$work" "EIDER_CRYPTO=openssl" "EIDER_CACHE_MAX=1G"; do
  # a value the machine's clang refuses (f0x before clang 23) fails both builds alike, with a message
  # that names each build's own temporary directory: the same exit code is then all there is to compare
  ENVS=$e; both "$p" build args.ei -o prog
  if [ "$(cat "$work/r.rc")" != 0 ] && same "$work/m.rc" "$work/r.rc"; then nok=$((nok + 2)); ENVS=; continue; fi
  ck any "$e"
  both "$p" build args.ei -o prog; ck hit "$e, unchanged"
  ENVS=; both "$p" build args.ei -o prog; ck any "without ${e%%=*} again"
done
both "$p" build main.ei -o prog --target x86_64-linux-musl; ck any "--target (as the full build: built, or the same reason why not)"
ok "each variable a build reads (EIDER_ROOT, HOME, EIDER_HOME, EIDER_CFLAGS, CC, EIDER_LLVM_CC, EIDER_LLVM_UNITS, EIDER_LLVM_LTO, EIDER_LLVM_FLOAT, LIBRARY_PATH, CPATH, C_INCLUDE_PATH, EIDER_SYSROOT, EIDER_CRYPTO) gives the full build's program"

# a C library that is rebuilt (the link key holds its contents, #265)
ldir=$work/lib
mkdir -p "$ldir"
mklib() { printf 'int answer(void) { return %s; }\n' "$1" > "$ldir/a.c" && ${CC:-cc} -c "$ldir/a.c" -o "$ldir/a.o" 2>/dev/null && rm -f "$ldir/libanswer.a" && ar rcs "$ldir/libanswer.a" "$ldir/a.o" 2>/dev/null; }
if mklib 1; then
  cp "$root/compiler/tests/driver/link_lib.ei" "$p/link_lib.ei"
  ENVS="EIDER_CFLAGS=-L$ldir"
  both "$p" run link_lib.ei -l answer; ck miss "a C library, the first run"; r1=$(cat "$work/m.out")
  both "$p" run link_lib.ei -l answer; ck hit "a C library, unchanged"
  mklib 2
  both "$p" run link_lib.ei -l answer; ck miss "a rebuilt C library"; r2=$(cat "$work/m.out")
  ENVS=
  [ "$r1" = 1 ] && [ "$r2" = 2 ] || { echo "FAIL manifest: a rebuilt C library should run the new code (1 then 2), not '$r1' then '$r2'"; fail=1; }
  ok "a rebuilt C library links the program again"
else
  echo "skip manifest (a rebuilt C library): cannot build a C library with ${CC:-cc} and ar"
fi

# ---- the same output: errors, and a program the lints warn about
both "$p" build main.ei -o prog; ck hit "before the error"
cp "$p/util.ei" "$work/util.keep"
printf 'pub fn name() -> str { 7 }\n' > "$p/util.ei"
both "$p" build main.ei -o prog; ck any "a type error in a module"
[ "$(cat "$work/m.rc")" = 1 ] && [ -s "$work/m.err" ] || { echo "FAIL manifest: a type error should be reported (exit 1), not exit $(cat "$work/m.rc")"; fail=1; }
rm "$p/util.ei"
both "$p" build main.ei -o prog; ck any "a module that is gone"
[ "$(cat "$work/m.rc")" = 1 ] || { echo "FAIL manifest: a module that is gone should be reported (exit 1), not exit $(cat "$work/m.rc")"; fail=1; }
cp "$work/util.keep" "$p/util.ei"
both "$p" build main.ei -o prog; ck hit "the module as it was"
both "$p" build nosuch.ei -o prog; ck any "a file that is not there"
printf 'fn keep(xs: List[u8]) -> List[u8] {\n    let ys = xs.copy()\n    ys\n}\n\nfn main() uses io {\n    let mut unused: List[u8] = List.new()\n    unused.push(1)\n    print(keep(unused).len())\n}\n' > "$p/warn.ei"
both "$p" build warn.ei -o prog; ck miss "a program the lints warn about"; w1=$(cat "$work/m.err")
both "$p" build warn.ei -o prog; ck hit "a program the lints warn about, unchanged"; w2=$(cat "$work/m.err")
[ "$w1" = "$w2" ] || { echo "FAIL manifest: the build from the manifest prints other text on stderr: '$w2', not '$w1'"; fail=1; }
ok "errors and warnings: the same text and exit code with a manifest present as without"

# ---- a damaged manifest is no manifest
d=$work/d
mkdir -p "$d"
printf 'fn main() uses io {\n    print("damage")\n}\n' > "$d/main.ei"
printf 'fn main() uses io {\n    print("the other")\n}\n' > "$d/other.ei"
C=$work/cache.d; R=$work/ref.d
both "$d" build other.ei -o prog; ck miss "damage: the other program"
othermf=$(find "$C/man" -type f)
cp "$othermf" "$work/other.manifest"
both "$d" build main.ei -o prog; ck miss "damage: the first build"
mf=$(find "$C/man" -type f ! -path "$othermf")
[ -f "$mf" ] || { echo "FAIL manifest: damage: no manifest to damage"; fail=1; mf=$work/none; }
cp "$mf" "$work/good.manifest"
size=$(wc -c < "$mf" | tr -d ' ')
for how in cut empty byte text other line; do
  case $how in
    cut) head -c $((size / 2)) "$work/good.manifest" > "$mf" ;;
    empty) : > "$mf" ;;
    byte) sed '2s/[0-9a-f]\([0-9a-f]*\)$/X\1/' "$work/good.manifest" > "$mf" ;;
    text) { cat "$work/good.manifest"; echo "more"; } > "$mf" ;;
    other) cp "$work/other.manifest" "$mf" ;;
    line) grep -v '^c' "$work/good.manifest" > "$mf" ;;
  esac
  if [ $how != other ] && same "$mf" "$work/good.manifest"; then echo "FAIL manifest: damage ($how): the test did not change the manifest"; fail=1; fi
  both "$d" build main.ei -o prog; ck miss "a damaged manifest ($how)"; ran "damage" "a damaged manifest ($how)"
  same "$mf" "$work/good.manifest" || { echo "FAIL manifest: damage ($how): the build did not write the manifest again"; fail=1; }
  both "$d" build main.ei -o prog; ck hit "after a damaged manifest ($how)"
done
ok "a manifest cut short, emptied, changed, extended, missing a line, or another program's: a full build and a good manifest again"

# ---- the cache
rm -rf "$C/bin"
both "$d" build main.ei -o prog; ck miss "the linked program removed from the cache"; ran "damage" "the linked program removed"
both "$d" build main.ei -o prog; ck hit "after the program is linked again"
rm -rf "$C/obj"
both "$d" build main.ei -o prog; ck hit "the objects removed, the program there"
EIDER_CACHE="$C" "$eiderc" cache size > "$work/size" 2>&1
grep -q "^man  *$(nman) files" "$work/size" || { echo "FAIL manifest: cache size does not count the manifests: $(cat "$work/size")"; fail=1; }
find "$C/man" "$C/bin" -type f -exec touch -d '2 hours ago' {} +
EIDER_CACHE="$C" EIDER_CACHE_MAX=1 "$eiderc" cache trim > /dev/null 2>&1
[ "$(nman)" = 0 ] || { echo "FAIL manifest: cache trim left $(nman) manifests not used for two hours"; fail=1; }
both "$d" build main.ei -o prog; ck miss "after a trim"
EIDER_CACHE="$C" "$eiderc" cache clean > /dev/null 2>&1
[ "$(nman)" = 0 ] || { echo "FAIL manifest: cache clean left $(nman) manifests"; fail=1; }
# a hit marks the units' objects used when the manifest was last marked more than five minutes ago
both "$d" build main.ei -o prog; ck miss "after a clean"
find "$C/obj" "$C/bin" "$C/man" -type f -exec touch -d '2 hours ago' {} +
both "$d" build main.ei -o prog; ck hit "entries not used for two hours"
EIDER_CACHE="$C" EIDER_CACHE_MAX=1 "$eiderc" cache trim > /dev/null 2>&1
[ "$(nman)" = 1 ] && [ -n "$(find "$C/obj" -type f)" ] && [ -n "$(find "$C/bin" -type f)" ] || { echo "FAIL manifest: a trim right after a hit removed the manifest, the objects or the program of that build"; fail=1; }
# off switches: no manifest is written
C=$work/cache.off
(cd "$d" && EIDER_CACHE="$C" EIDER_MANIFEST=0 "$eiderc" build main.ei -o prog && EIDER_CACHE="$C" EIDER_MANIFEST=off "$eiderc" build main.ei -o prog && EIDER_CACHE=off "$eiderc" build main.ei -o prog) || { echo "FAIL manifest: a build with the manifest or the cache off"; fail=1; }
[ "$(nman)" = 0 ] && [ -d "$C/bin" ] || { echo "FAIL manifest: EIDER_MANIFEST=0 wrote $(nman) manifests"; fail=1; }
same "$d/prog" "$work/r.bin" || { echo "FAIL manifest: the program built with the cache off differs"; fail=1; }
ok "the cache: a program that is gone is built again, objects are not needed, size counts manifests, trim and clean remove them, a hit marks its entries used, EIDER_MANIFEST=0 and EIDER_CACHE=off write none"

# eight builds at once into an empty cache
C=$work/cache.par
for i in 1 2 3 4 5 6 7 8; do
  (cd "$d" && EIDER_CACHE="$C" "$eiderc" build main.ei -o "par$i" > "$work/par$i.log" 2>&1 || echo "$i: exit $?" >> "$work/par.fail") &
done
wait
[ ! -f "$work/par.fail" ] || { echo "FAIL manifest: a concurrent build failed: $(cat "$work/par.fail")"; fail=1; }
for i in 1 2 3 4 5 6 7 8; do same "$d/par$i" "$work/r.bin" || { echo "FAIL manifest: concurrent build $i made another program"; fail=1; }; done
[ "$(nman)" = 1 ] || { echo "FAIL manifest: eight builds of one program should leave 1 manifest, not $(nman)"; fail=1; }
[ -z "$(ls "$C/tmp")" ] || { echo "FAIL manifest: concurrent builds left work directories"; fail=1; }
both "$d" build main.ei -o prog; ck hit "after eight concurrent builds"
ok "eight builds at once into an empty cache: every program right, one whole manifest, then a hit"

if [ $fail = 0 ]; then echo "ok   manifest: $nok builds, each the same as the full build (exit code, stdout, stderr, program)"; fi
exit $fail
