#!/bin/sh
# One command for a release: qualify, then publish (docs/site/tooling/releases.md, "One command"; #252).
#
#   sh scripts/ship.sh <version> [--dry-run] [--pending] [--allow-skipped-legs] [--unsigned]
#
# 1. Qualification (scripts/qualify.sh: proofs and memory safety). A record for this very state
#    (target/qualification/<commit>.txt: the commit, the siblings, the toolchain) that says
#    `result: qualified` is accepted as it is; otherwise qualify.sh runs. A result of `failed` or
#    `incomplete` stops here, with the lines that failed or were skipped.
#    --pending publishes without it, as `qualification = "pending"` (publish.sh's own behaviour).
# 2. scripts/publish.sh <version> (release.sh's unit and functional tests, the build, the signature,
#    the tag and the GitHub release), told of the record: RELEASE.toml says `qualification =
#    "qualified"`, the notes say so, and the record goes into the release as QUALIFICATION.txt
#    with a signature of its own.
# --dry-run, --allow-skipped-legs and --unsigned (a draft for the Sign release workflow) are publish.sh's. Each step says what it runs or reuses, and why.
cd "$(dirname "$0")/.." || exit 1
die() { echo "ship: $*" >&2; exit 1; }
want=
pending=
pass=
for a in "$@"; do
  case $a in
    --pending) pending=1 ;;
    --dry-run|--allow-skipped-legs|--unsigned) pass="$pass $a" ;;
    -*) die "unknown option $a (--dry-run, --pending, --allow-skipped-legs, --unsigned)" ;;
    *) [ -z "$want" ] || die "one version only"; want=$a ;;
  esac
done
[ -n "$want" ] || { echo "usage: sh scripts/ship.sh <version> [--dry-run] [--pending] [--allow-skipped-legs] [--unsigned]" >&2; exit 2; }
[ -z "$(git status --porcelain)" ] || { git status --short | head -10 >&2; die "the tree is not clean: commit or remove these first"; }
commit=$(git rev-parse HEAD)
rec=target/qualification/$commit.txt
unset EIDER_QUALIFICATION
if [ -n "$pending" ]; then
  echo "ship: --pending: publishing without a qualification record (RELEASE.toml: qualification = \"pending\")"
else
  # the state a record must be for: what qualify.sh writes under its result line
  state=$(VERIFY_SCOPE=qualify EIDER_SANITIZERS=1 sh scripts/verify-stamp.sh key) || die "the tree is not clean"
  why=
  if [ ! -f "$rec" ]; then why="no record for this commit ($rec)"
  elif [ "$(sed -n 1p "$rec")" != "result: qualified" ]; then why="the record says \`$(sed -n 1p "$rec")\`"
  elif [ "$(awk 'NR > 2 && $0 == "" { exit } NR > 2' "$rec")" != "$state" ]; then why="the record is for another state (the siblings or the toolchain changed)"
  fi
  if [ -z "$why" ]; then
    echo "ship: qualification reused: $rec says qualified for this commit, the siblings and the toolchain"
  else
    echo "ship: qualification not reused: $why"
    echo "ship: sh scripts/qualify.sh"
    sh scripts/qualify.sh
    rc=$?
    if [ $rc != 0 ]; then
      [ -f "$rec" ] && grep -E "^(FAIL|skip)" "$rec" | sed 's/^/ship:   /' >&2
      [ $rc = 2 ] && die "qualification is incomplete: the checks above were skipped (install what they need: scripts/release-env/), or publish it as pending with --pending"
      die "qualification failed (the lines above; logs in target/qualification/), or publish it as pending with --pending"
    fi
  fi
  EIDER_QUALIFICATION=$(pwd -P)/$rec
  export EIDER_QUALIFICATION
fi
echo "ship: sh scripts/publish.sh $want$pass"
# shellcheck disable=SC2086
sh scripts/publish.sh "$want" $pass || die "scripts/publish.sh failed"
