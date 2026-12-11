#!/bin/sh
# Differential check of the compile-time interpreter against the compiled code (workstream C of #246): gen.ei writes
# programs of total integer functions that main evaluates both ways (`const C = comptime f(..)` and `f(..)`) and
# compares. Usage: sh tests/safety/diff/run.sh [eiderc-or-scripts/ei] [programs] [functions per program] [first seed]
cd "$(dirname "$0")/../../.." || exit 1
E=${1:-scripts/ei}
N=${2:-5}
K=${3:-60}
S0=${4:-1}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
bad=0
# gen: integer functions; gen2: List, String, Map and record values with copies and aliases; gen3: closures (snapshot captures, nesting, function values) and trait dispatch;
# gen4: values read in place (a matched `get`, a part of one, loop variables) with and without writes of what they were read from;
# gen5: an operand that shares, moves or frees the root of a reference before the access through it is made (#279)
for g in gen gen2 gen3 gen4 gen5; do
  $E build tests/safety/diff/$g.ei -o "$T/$g" >"$T/log" 2>&1 || { echo "FAIL safety diff: cannot build $g.ei"; head -5 "$T/log"; exit 1; }
  i=0
  while [ $i -lt "$N" ]; do
    seed=$((S0 + i)); i=$((i + 1))
    "$T/$g" "$seed" "$K" > "$T/p.ei"
    got=$($E run "$T/p.ei" 2>&1)
    if [ "$got" != "done" ]; then
      bad=1; cp "$T/p.ei" "diff_fail_${g}_$seed.ei"; echo "FAIL safety diff ($g): seed $seed: $(echo "$got" | head -3 | tr '\n' ' ') (kept diff_fail_${g}_$seed.ei)"
    fi
  done
done
# gen5's rejected programs: each function has one access through a reference whose operand empties or replaces the
# root, so `check` reports one E0308 per function and nothing else
i=0
while [ $i -lt "$N" ]; do
  seed=$((S0 + i)); i=$((i + 1))
  "$T/gen5" "$seed" "$K" reject > "$T/p.ei"
  $E check "$T/p.ei" > "$T/log" 2>&1
  n308=$(grep -c '^error\[E0308\]' "$T/log"); nerr=$(grep -c '^error\[' "$T/log")
  if [ "$n308" != "$K" ] || [ "$nerr" != "$K" ]; then
    bad=1; cp "$T/p.ei" "diff_fail_gen5_reject_$seed.ei"; echo "FAIL safety diff (gen5 reject): seed $seed: $n308 E0308 of $nerr errors, expected $K (kept diff_fail_gen5_reject_$seed.ei)"
  fi
done
[ $bad = 0 ] && echo "ok   safety diff: $N programs x $K functions of each generator: the compile-time interpreter and the compiled code agree; every rejected access of gen5 is E0308"
exit $bad
