#!/bin/sh
# Qualification: proofs and memory safety, run apart from a release (docs/site/tooling/releases.md,
# "Release tests and qualification").
#
#   scripts/qualify.sh
#
# Runs verify.sh in its qualify scope, selfhost.sh (with its leak check) and the full clang matrix,
# then writes target/qualification/<commit>.txt: the state tested (commits and toolchain,
# scripts/verify-stamp.sh), every ok/FAIL/skip line, and the result:
#   qualified     everything ran and passed
#   incomplete    nothing failed, but something was skipped (exit 2)
#   failed        something failed (exit 1)
# What already passed with the same inputs is not run again (scripts/green.sh): its ok lines are in the
# record with a `reused` line that says where they come from. VERIFY_ALL=1 runs everything.
# The tree must be clean.
cd "$(dirname "$0")/.." || exit 1
export VERIFY_SCOPE=qualify EIDER_SANITIZERS=1
state=$(sh scripts/verify-stamp.sh key) || { echo "qualify: the tree is not clean: commit or remove first" >&2; exit 1; }
commit=$(git rev-parse HEAD)
out=target/qualification
mkdir -p $out
rc=0
echo "qualify: sh scripts/verify.sh (qualify scope)"
sh scripts/verify.sh > $out/verify.log 2>&1 || rc=1
tail -1 $out/verify.log | grep -q "^ALL GREEN" || rc=1
echo "qualify: sh scripts/selfhost.sh"
key=$(sh scripts/green.sh key selfhost)
if ! sh scripts/green.sh show "$key" > $out/selfhost.log; then
  if sh scripts/selfhost.sh > $out/selfhost.log 2>&1 && grep -q SELF-HOSTED $out/selfhost.log; then
    echo "ok   selfhost (SELF-HOSTED)" | tee -a $out/selfhost.log | sh scripts/green.sh write "$key" selfhost
  else rc=1; echo "FAIL selfhost" >> $out/selfhost.log; fi
fi
echo "qualify: sh scripts/clang-matrix.sh"
sh scripts/clang-matrix.sh > $out/matrix.log 2>&1
mrc=$?
[ $mrc = 0 ] || [ $mrc = 2 ] || rc=1
results=$(cat $out/verify.log $out/matrix.log | grep -E "^(ok|FAIL|skip|reused)"; grep -E "^(ok   selfhost|FAIL|reused)" $out/selfhost.log)
if [ $rc != 0 ] || echo "$results" | grep -q "^FAIL"; then result=failed; rc=1
elif echo "$results" | grep -q "^skip"; then result=incomplete; rc=2
else result=qualified
fi
{ echo "result: $result"; echo; echo "$state"; echo; echo "$results"; } > $out/$commit.txt
echo "qualify: $result ($out/$commit.txt)"
exit $rc
