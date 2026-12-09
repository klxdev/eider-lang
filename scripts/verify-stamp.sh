#!/bin/sh
# Remembers a green verify, so that releasing doesn't repeat it (#134).
#
#   sh scripts/verify-stamp.sh write <log>   verify.sh ended ALL GREEN: record it (target/verify-green.*)
#   sh scripts/verify-stamp.sh check         exit 0 when the recorded run is for this very state
#   sh scripts/verify-stamp.sh key           print the state a run is recorded for
#   sh scripts/verify-stamp.sh write-selfhost / check-selfhost    the same for scripts/selfhost.sh
#   sh scripts/verify-stamp.sh write-compiler <binary> <key>      test-compiler.sh passed on <binary>;
#                                    <key> is what `key` printed before the tests ran
#   sh scripts/verify-stamp.sh check-compiler <binary>            exit 0 when <binary> is byte for byte
#                                    that one, in this state, with the same compiler settings
#   sh scripts/verify-stamp.sh why verify | selfhost | compiler <binary>
#                                    one line saying why the record is or is not reused: what was
#                                    compared and the first part that differs (#253)
#
# The state: the eider-lang commit (the tree must be clean: a dirty tree has no state, so
# nothing is recorded or accepted), the commit of each sibling (EIDER_SIBLINGS, default ..;
# dirty or absent is part of the state), and the versions of the toolchain that matters (cc,
# clang, gcc, wasm-ld, node, zig). A stamp that doesn't match, or a log that doesn't end in
# `ALL GREEN`, means verify runs again.
cd "$(dirname "$0")/.." || exit 1
here=$(pwd -P)
sibs=${EIDER_SIBLINGS:-$here/..}
key() {
  if [ -n "$(git status --porcelain)" ]; then echo dirty; return 1; fi
  echo "scope ${VERIFY_SCOPE:-all}"
  echo "eider-lang $(git rev-parse HEAD)"
  for r in eider-analyzer tree-sitter-eider eider-profiler eider-toml eider-json eider-markdown eider-logging eider-command eider-proto eider-http eider-rpc eider-openapi eider-compression eider-tls eider-postgres eider-sql eider-tracing eider-kv eider-auth eider-template; do
    case $r in
      eider-analyzer) d=${EIDER_ANALYZER:-$sibs/$r} ;;
      tree-sitter-eider) d=${TREE_SITTER_EIDER:-$sibs/$r} ;;
      eider-profiler) d=${EIDER_PROFILER:-$sibs/$r} ;;
      eider-toml) d=${EIDER_TOML:-$sibs/$r} ;;
      eider-json) d=${EIDER_JSON:-$sibs/$r} ;;
      eider-markdown) d=${EIDER_MARKDOWN:-$sibs/$r} ;;
      eider-logging) d=${EIDER_LOGGING:-$sibs/$r} ;;
      eider-command) d=${EIDER_COMMAND:-$sibs/$r} ;;
      eider-proto) d=${EIDER_PROTO:-$sibs/$r} ;;
      eider-http) d=${EIDER_HTTP:-$sibs/$r} ;;
      eider-rpc) d=${EIDER_RPC:-$sibs/$r} ;;
      eider-openapi) d=${EIDER_OPENAPI:-$sibs/$r} ;;
      eider-compression) d=${EIDER_COMPRESSION:-$sibs/$r} ;;
      eider-tls) d=${EIDER_TLS:-$sibs/$r} ;;
      eider-postgres) d=${EIDER_POSTGRES:-$sibs/$r} ;;
      eider-sql) d=${EIDER_SQL:-$sibs/$r} ;;
      eider-tracing) d=${EIDER_TRACING:-$sibs/$r} ;;
      eider-kv) d=${EIDER_KV:-$sibs/$r} ;;
      eider-auth) d=${EIDER_AUTH:-$sibs/$r} ;;
      eider-template) d=${EIDER_TEMPLATE:-$sibs/$r} ;;
    esac
    if [ ! -d "$d" ]; then echo "$r absent"; continue; fi
    if [ -n "$(git -C "$d" status --porcelain 2>/dev/null)" ]; then echo "$r dirty"; continue; fi
    echo "$r $(git -C "$d" rev-parse HEAD 2>/dev/null || echo none)"
  done
  for c in "${CC:-cc}" clang gcc; do
    echo "$c $("$c" --version 2>/dev/null | head -1)"
  done
  echo "wasm-ld $(wasm-ld --version 2>/dev/null | head -1)"
  echo "node $(node --version 2>/dev/null)"
  echo "zig $(zig version 2>/dev/null)"
}
# what changes a compiler test run beyond the state
settings() { echo "sanitizers ${EIDER_SANITIZERS:-1}"; echo "llvm-cc ${EIDER_LLVM_CC:-clang}"; echo "cflags $EIDER_CFLAGS"; }
# why <record's key file> <the key now>: the reason a record is not reused, or nothing when it matches
differs() {
  [ -f "$1" ] || { echo "no earlier run is recorded ($1)"; return; }
  printf '%s\n' "$2" > target/stamp-now.$$
  # the first line that differs: the part's name is its first word
  d=$(diff "$1" target/stamp-now.$$ | sed -n 's/^[<>] //p' | head -2)
  rm -f target/stamp-now.$$
  [ -z "$d" ] && return
  was=$(printf '%s\n' "$d" | sed -n 1p); now=$(printf '%s\n' "$d" | sed -n 2p)
  echo "${was%% *} differs: recorded \`${was#* }\`, now \`${now#* }\`"
}
compared="compared: scope, the eider-lang commit, each sibling's commit, the toolchain versions"
why() {
  k=$(key) || { echo "not reused: the tree has uncommitted changes, so it has no state to compare (git status)"; return; }
  case $1 in
    verify)
      r=$(differs target/verify-green.key "$k")
      if [ -n "$r" ]; then echo "not reused: $r ($compared)"
      elif ! tail -1 target/verify-green.log 2>/dev/null | grep -q "^ALL GREEN$"; then echo "not reused: the recorded verify log does not end in ALL GREEN (target/verify-green.log)"
      else echo "reused: the recorded verify is for this state ($compared)"; fi ;;
    selfhost)
      r=$(differs target/selfhost-green.key "$k")
      if [ -n "$r" ]; then echo "not reused: $r ($compared)"; else echo "reused: the recorded selfhost is for this state ($compared)"; fi ;;
    compiler)
      r=$(differs target/compiler-green.key "$(printf '%s\n' "$k"; settings)")
      if [ -n "$r" ]; then echo "not reused: $r ($compared, the compiler settings, the binary)"
      elif ! cmp -s "$2" target/compiler-green.bin; then echo "not reused: the binary differs from the one verify.sh tested (target/compiler-green.bin)"
      else echo "reused: verify.sh passed the tests on this same binary, for this state and settings"; fi ;;
    *) echo "usage: sh scripts/verify-stamp.sh why verify | selfhost | compiler <binary>" >&2; return 2 ;;
  esac
}
mkdir -p target
case $1 in
  why) why "$2" "$3" ;;
  write-compiler)
    rm -f target/compiler-green.key target/compiler-green.bin
    k=$(key) && [ "$k" = "$3" ] || exit 0
    cp "$2" target/compiler-green.bin && { printf '%s\n' "$k"; settings; } > target/compiler-green.key ;;
  check-compiler)
    k=$(key) || exit 1
    [ -f target/compiler-green.key ] && [ "$(cat target/compiler-green.key)" = "$(printf '%s\n' "$k"; settings)" ] && cmp -s "$2" target/compiler-green.bin ;;
  key) key ;;
  write)
    [ -f "$2" ] || { echo "verify-stamp: write needs the log" >&2; exit 2; }
    k=$(key) || { echo "verify-stamp: the tree is dirty: not recorded"; rm -f target/verify-green.key; exit 0; }
    printf '%s\n' "$k" > target/verify-green.key
    cp "$2" target/verify-green.log ;;
  check)
    k=$(key) || exit 1
    [ -f target/verify-green.key ] && [ "$(cat target/verify-green.key)" = "$k" ] && tail -1 target/verify-green.log 2>/dev/null | grep -q "^ALL GREEN$" ;;
  write-selfhost)
    k=$(key) || exit 0
    printf '%s\n' "$k" > target/selfhost-green.key ;;
  check-selfhost)
    k=$(key) || exit 1
    [ -f target/selfhost-green.key ] && [ "$(cat target/selfhost-green.key)" = "$k" ] ;;
  *) echo "usage: sh scripts/verify-stamp.sh write <log> | check | key | write-selfhost | check-selfhost | write-compiler <binary> <key> | check-compiler <binary> | why verify|selfhost|compiler <binary>" >&2; exit 2 ;;
esac
