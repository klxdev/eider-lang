#!/bin/sh
# Remembers which tests passed on which inputs, so that a run repeats only what a change can affect
# (docs/site/tooling/releases.md, "What a test run repeats"; docs/decisions.md C992).
#
#   sh scripts/green.sh key <unit> [arg]     the unit's key: a hash of everything the unit's result
#                                            depends on (below)
#   sh scripts/green.sh show <key>           when a record has that key: prints the recorded ok lines and a
#                                            `reused` line, exit 0; else exit 1
#   sh scripts/green.sh write <key> <unit> [arg] <log
#                                            records the ok lines on stdin. Nothing is recorded when the log has
#                                            a FAIL or a skip, has no ok line, or the inputs changed meanwhile
#   sh scripts/green.sh why <unit> [arg]     which inputs changed since the unit's last green run
#
# A unit is a leg of scripts/verify.sh (compiler, driver, safety, sanfuzz, seed, std, ...), `tool-<library>` (one
# library of scripts/check-tools.sh), `clang-<N>` and `clang-<N>-quick` (one version of
# scripts/clang-matrix.sh), `selfhost`, or `oracle` with the compiler binary it tests
# (scripts/test-compiler.sh).
#
# The inputs in a key:
#   - the content of every file of the checkout (committed or not) except the ones listed for the
#     unit in `ignored` below. The list says what a unit does NOT read, so a new file, or one nobody
#     thought about, counts as an input of every unit;
#   - the versions of the tools (C compilers, linkers, node, zig, Lean, CBMC, the emulator) and the C library;
#   - every EIDER_*, VERIFY_*, SAN* setting that changes what is tested, and CC, CXX, WASM_CC;
#   - for `tool-*`: the content of the library's checkout and of the siblings it builds on;
#   - for `oracle`: the compiler binary.
# A run with the sanitizers on (EIDER_SANITIZERS=1) does all of what one without them does and more, so
# its record is also accepted for EIDER_SANITIZERS=0; a full clang-<N> also for clang-<N>-quick.
#
# Records are files in $EIDER_GREEN_DIR (default target/green); copy the directory to keep them when a
# test machine goes. VERIFY_ALL=1 ignores the records (and still writes them): everything runs.
cd "$(dirname "$0")/.." || exit 1
here=$(pwd -P)
G=${EIDER_GREEN_DIR:-$here/target/green}
sibs=${EIDER_SIBLINGS:-$here/..}

# ignored <unit>: an extended regular expression of the paths the unit does not read
ignored() {
  # prose and what only people read: read by the docs and misc legs
  prose='^[A-Z]+[.]md$|^LICENSE$|^docs/|^[.]claude/|^[.]github/'
  # these scripts release or measure; no test runs them
  prose="$prose|^scripts/(ship|publish|qualify|release|sign-release|release-key|bench|build-bench|frontend-bench|idle-bench|llvm-bench|task-bench|profile-compiler)[.]sh\$"
  # the C core's, CBMC's and this script's tests: C and shell files that only the legs core, memsafe and misc read
  ctests='^tests/(core|cbmc|green)/.*[.](c|sh)$|^scripts/side-by-side[.]sh$'
  # the tests of other legs: `own` is what this one reads of tests/ and compiler/tests/
  case $1 in
    docs|misc) echo '^$'; return ;;
    # the front-end sweep, fmt and the fuzzer read every .ei file there is
    compiler|driver|safety|sanfuzz|oracle) echo "$prose|$ctests|^proofs/"; return ;;
    # the proofs and CBMC read the model and the C core, not the compiler
    memsafe) echo "$prose|^(compiler|std|packages|examples|debug|seed)/|^(compiler/)?tests/|^install[.]sh\$ own tests/cbmc/"; return ;;
    core) own='tests/core/' ;; # (tls_park.sh there builds a program with the Eider compiler)
    std) own='tests/std/' ;;
    export) own='tests/export/' ;;
    crypto) own='tests/crypto/' ;;
    eider) own='(tests/eider/|install[.]sh)' ;;
    pkg) own='tests/pkg/' ;;
    gcc|clang|asan|tsan) own='tests/run' ;;
    clang-*-quick) own='tests/(run|checks|oracle)' ;;
    tool-*) own='tests/crypto/' ;;
    *) echo "$prose|$ctests|^proofs/"; return ;;
  esac
  [ "$1" = core ] || prose="$prose|$ctests"
  echo "$prose|^proofs/|^(compiler/)?tests/|^install[.]sh\$ own $own"
}
# tree <dir> [regex of ignored paths] [regex of own paths]: a line per file, `<hash> <path>`
tree() {
  (cd "$1" && git ls-files -co --exclude-standard 2>/dev/null | sort -u | {
    if [ -n "$2" ]; then awk -v ig="$2" -v own="$3" '(own != "" && $0 ~ ("^" own)) || $0 !~ ig'; else cat; fi
  } | while IFS= read -r f; do [ -f "$f" ] && printf '%s\n' "$f"; done >"$T/names"
  git hash-object --stdin-paths <"$T/names" | paste -d' ' - "$T/names")
}
sib_dir() {
  case $1 in
    eider-analyzer) echo "${EIDER_ANALYZER:-$sibs/$1}" ;;
    tree-sitter-eider) echo "${TREE_SITTER_EIDER:-$sibs/$1}" ;;
    *) v=EIDER_$(echo "${1#eider-}" | tr 'a-z' 'A-Z'); eval "echo \"\${$v:-$sibs/$1}\"" ;;
  esac
}
# what a library's tests build besides itself (scripts/check-tools.sh `needs`, and json, which most use)
uses() {
  case $1 in
    tool-analyzer) echo "eider-analyzer tree-sitter-eider" ;;
    tool-tree-sitter) echo "tree-sitter-eider" ;;
    tool-*) echo "eider-${1#tool-}"; for d in $(sh scripts/check-tools.sh --needs "${1#tool-}") json; do echo "eider-$d"; done ;;
  esac
}
first() { "$@" 2>/dev/null | head -1; }
# inputs <unit> <arg> <sanitizers>: the text whose hash is the key
inputs() {
  echo "unit ${1%-quick}"; case $1 in *-quick) echo "quick" ;; esac
  echo "sanitizers $3"
  # (compiled here, not in the environment of one machine: paths and job counts are left out)
  env | grep -E '^(EIDER_[A-Z0-9_]*|VERIFY_[A-Z0-9_]*|SAN|SEED|CC|CXX|WASM_CC)=' |
    grep -vE '^(EIDER_(SANITIZERS|LLVM_CC|SIBLINGS|HOME|CACHE|CACHE_MAX|GREEN_DIR|TOOLCHAIN|ROOT|QUALIFICATION|CLANG_[A-Z0-9]*|MATRIX_BUILDER|JOBS|[A-Z]*_JOBS|SYSROOT[A-Z0-9_]*|ANALYZER|PROFILER|TOML|JSON|MARKDOWN|LOGGING|COMMAND|PROTO|HTTP|RPC|OPENAPI|COMPRESSION|TLS|POSTGRES|SQL|TRACING|KV|AUTH|TEMPLATE)|VERIFY_(SCOPE|ONLY|JOBS|ALL|NOVENDOR|CACHE))=' | sort
  echo "llvm-cc $(first "${EIDER_LLVM_CC:-clang}" --version)"
  for c in "${CC:-cc}" "${CXX:-c++}" clang gcc "${WASM_CC:-clang}" wasm-ld node zig; do
    case $c in zig) v=$(first zig version) ;; *) v=$(first $c --version) ;; esac
    echo "$c $v"
  done
  echo "libc $(first ldd --version)"
  echo "machine $(uname -m)"
  case $1 in memsafe) echo "lean $(first lean --version)"; echo "cbmc $(first cbmc --version)" ;; driver) echo "qemu $(first qemu-aarch64 --version)" ;; esac
  # the programs the libraries' interoperability tests use when they are there
  case $1 in tool-*) for c in openssl curl python3 psql nghttp; do echo "$c $(command -v $c >/dev/null && first $c $([ $c = openssl ] && echo version || echo --version))"; done ;; esac
  # the C library the cross builds link
  case $1 in driver) for d in "$EIDER_SYSROOT" "$EIDER_SYSROOT_AARCH64"; do echo "sysroot $(git hash-object "$d/usr/lib/libc.a" 2>/dev/null || echo none)"; done ;; esac
  # the backends that are built (not what the tests build there: sanitizer builds, scratch files)
  case $1 in crypto|tool-*|eider|pkg) (cd target/crypto 2>/dev/null && ls -d */ 2>/dev/null | grep -vE '^(test|fetch)/|-(san|src)/$' | sed 's/^/crypto-backend /') ;; esac
  case $1 in oracle|compiler|selfhost|clang-*) echo "landlock $(grep -c '_sys_landlock_create_ruleset$' /proc/kallsyms 2>/dev/null)" ;; esac
  # clang-<N>: which clang that is (its path is not an input: its version is)
  case $1 in oracle) echo "binary $(git hash-object "$2")" ;; clang-*) echo "clang $(first "$2" --version)" ;; esac
  ig=$(ignored "$1"); own=; case $ig in *" own "*) own=${ig##* own }; ig=${ig% own *} ;; esac
  tree . "$ig" "$own"
  for r in $(uses "$1" | sort -u); do
    d=$(sib_dir "$r")
    if [ -d "$d" ]; then tree "$d" | sed "s|^\([0-9a-f]*\) |\1 $r/|"; else echo "$r absent"; fi
  done
}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
key() { inputs "$1" "$2" "${3:-${EIDER_SANITIZERS:-1}}" >"$T/inputs"; echo "$1-$(git hash-object "$T/inputs" | cut -c1-24)"; }

case $1 in
  key)
    k=$(key "$2" "$3")
    # the records of runs that did more are as good (see the top)
    [ "${EIDER_SANITIZERS:-1}" = 0 ] && k="$k $(key "$2" "$3" 1)"
    case $2 in clang-*-quick) for s in 1 0; do k="$k $(key "${2%-quick}" "$3" $s)"; done ;; esac
    echo $k ;;
  show)
    [ "${VERIFY_ALL:-0}" = 1 ] && exit 1
    for k in $2; do
      f=$G/$k.ok
      [ -f "$f" ] || continue
      sed '1d' "$f"
      echo "reused ${k%-*}: these inputs passed before ($(sed -n '1s/^# //p' "$f"); VERIFY_ALL=1 runs it again)"
      exit 0
    done
    exit 1 ;;
  write)
    k=${2%% *}
    cat >"$T/log"
    # (without Landlock in the kernel some sandbox rules can't be tested, which the compiler leg accepts: the
    # kernel's list is in that key)
    grep -v '^skip sandbox: the kernel has no Landlock' "$T/log" | grep -qi '^ *\(FAIL\|skip\)' && exit 0
    grep -q '^ok' "$T/log" || exit 0
    # the files may have changed while the tests ran: then nobody knows what was tested
    [ "$(key "$3" "$4")" = "$k" ] || exit 0
    mkdir -p "$G" || exit 0
    { echo "# at $(git rev-parse --short HEAD 2>/dev/null)$([ -n "$(git status --porcelain)" ] && echo ' with uncommitted changes'), $(date -u +%Y-%m-%dT%H:%MZ)"
      grep -v '^reused ' "$T/log"; } >"$G/$k.ok.$$" && mv "$G/$k.ok.$$" "$G/$k.ok"
    cp "$T/inputs" "$G/$3.last" ;;
  why)
    key "$2" "$3" >/dev/null
    [ -f "$G/$2.last" ] || { echo "$2: no green run is recorded in $G"; exit 0; }
    n=$(diff "$G/$2.last" "$T/inputs" | grep -c '^[<>]')
    if [ "$n" = 0 ]; then echo "$2: nothing changed since its last green run"
    else echo "$2: changed since its last green run: $(diff "$G/$2.last" "$T/inputs" | sed -n 's/^[<>] //p' | awk '{ print ($1 ~ /^[0-9a-f]+$/ && length($1) >= 40) ? $2 : $1 }' | sort -u | head -8 | paste -sd, - | sed 's/,/, /g')$([ "$n" -gt 16 ] && echo ', ...')"; fi ;;
  *) sed -n '2,20p' "$0"; exit 2 ;;
esac
