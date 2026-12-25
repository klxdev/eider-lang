# Sourced by a test script whose checks don't depend on each other: runs them side by side, printing in
# the order of the script (tests/core/run.sh, tests/cbmc/run.sh). The script is read once per check:
#
#   . scripts/side-by-side.sh           after the cd to the root; the script's own path in $self, and
#                                       how many at once in $jobs
#   mine <name> "$@" || return          first in each check's function: is it this process's turn? The name and
#                                       arguments are what a check is known by: no two may be the same
#   note "skip ..."                     a line that belongs to no check: printed once
#   side_by_side                        last: the exit status of the script
#
# A check that prints no ok, FAIL or skip line did not run, which is a failure.
turn_mode=all; turn_want=
case $1 in --check) turn_mode=one; turn_want=$2; shift 2 ;; --list) turn_mode=list; turn_out=$2; shift 2 ;; esac
if [ $turn_mode = all ]; then
  R=$(mktemp -d)
  trap 'rm -rf "$R"' EXIT
  : >"$R/list"
  # what the script prints outside its checks comes from this pass
  sh "$self" --list "$R/list" || { echo "FAIL $self: cannot list its checks"; exit 1; }
  [ -z "$(sort "$R/list" | uniq -d)" ] || { echo "FAIL $self: two checks have one name: $(sort "$R/list" | uniq -d | head -1)"; exit 1; }
  [ -s "$R/list" ] || { echo "FAIL $self: it has no checks"; exit 1; }
  awk '{ print NR }' "$R/list" | xargs -P "$jobs" -I{} sh -c 'sh "$1" --check "$(sed -n "$3p" "$2/list")" >"$2/$3.out" 2>&1; echo $? >"$2/$3.rc"' one "$self" "$R" {}
  turn_fail=0; k=0
  while IFS= read -r l; do
    k=$((k + 1))
    cat "$R/$k.out"
    if [ "$(cat "$R/$k.rc" 2>/dev/null)" != 0 ]; then
      turn_fail=1
      grep -q '^FAIL' "$R/$k.out" || echo "FAIL $self: \`$l\` stopped with exit $(cat "$R/$k.rc" 2>/dev/null) and no FAIL line"
    elif ! grep -q '^\(ok\|skip\) ' "$R/$k.out"; then turn_fail=1; echo "FAIL $self: \`$l\` did not run"; fi
  done <"$R/list"
  exit $turn_fail
fi
mine() {
  if [ $turn_mode = list ]; then echo "$*" >>"$turn_out"; return 1; fi
  [ "$*" = "$turn_want" ]
}
note() { [ $turn_mode = one ] || echo "$1"; }
side_by_side() { exit $fail; }
