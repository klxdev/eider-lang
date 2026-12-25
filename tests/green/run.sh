#!/bin/sh
# scripts/green.sh in a small repository of its own: a record is used for the same inputs only. Every
# line of docs/site/tooling/releases.md's "What a test run repeats" that says what must run is a check here.
cd "$(dirname "$0")/../.." || exit 1
root=$(pwd -P)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
for v in $(env | sed -n 's/^\(EIDER_[A-Z0-9_]*\|VERIFY_[A-Z0-9_]*\|SAN\|SEED\|CC\|CXX\|WASM_CC\)=.*/\1/p'); do unset "$v"; done
r=$T/eider-lang
mkdir -p "$r/scripts" "$r/std" "$r/core" "$r/compiler" "$r/docs" "$r/tests/std" "$r/tests/core" "$r/tests/cbmc" "$r/tests/run" "$r/tests/pkg" "$T/eider-http/scripts" "$T/eider-logging" "$T/eider-toml"
cp "$root/scripts/green.sh" "$root/scripts/check-tools.sh" "$r/scripts/"
for f in VERSION README.md docs/a.md install.sh std/a.ei core/a.c compiler/main.ei tests/std/a.ei tests/core/a.c tests/core/a.ei tests/cbmc/a.c scripts/side-by-side.sh tests/run/a.ei tests/pkg/a.sh scripts/verify.sh scripts/ship.sh; do echo one >"$r/$f"; done
echo target/ >"$r/.gitignore"
for d in eider-http eider-logging eider-toml; do echo one >"$T/$d/a.ei"; (cd "$T/$d" && git init -q); done
mkdir -p "$T/eider-toml/scripts"
echo 'DEPS="logging"' >"$T/eider-http/scripts/env.sh"; echo 'DEPS=""' >"$T/eider-toml/scripts/env.sh"
cd "$r" && git init -q && git add -A && git -c user.name=t -c user.email=t@t commit -qm one
n=0; fail=0
ok() { n=$((n + 1)); }
no() { echo "FAIL green: $1"; fail=1; }
g() { sh scripts/green.sh "$@"; }
pass() { echo "ok   $1 fine" | g write "$(g key "$1")" "$1"; }
runs() { if g show "$(g key "$1")" >"$T/out"; then no "$2: $1 was reused"; else ok; fi; }
kept() { if g show "$(g key "$1")" >"$T/out" && grep -q "^ok   $1 fine" "$T/out" && grep -q "^reused $1: " "$T/out"; then ok; else no "$2: $1 was not reused"; fi; }
all="compiler driver safety sanfuzz seed docs misc std core gcc tsan pkg eider crypto export memsafe tool-http tool-toml clang-20-quick selfhost"

# each <what> <units that must run | all | none>: checks every unit, four at a time
cat >"$T/one" <<'EOF'
if sh scripts/green.sh show "$(sh scripts/green.sh key "$1")" >"$2/$1" && grep -q "^ok   $1 fine" "$2/$1" && grep -q "^reused $1: " "$2/$1"; then echo kept; else echo runs; fi >"$2/$1.is"
EOF
each() {
  rm -rf "$T/each"; mkdir "$T/each"
  printf '%s\n' $all | xargs -P 4 -I{} sh "$T/one" {} "$T/each"
  for u in $all; do
    case " $2 " in *" $u "*|" all ") want=runs ;; *) want=kept ;; esac
    is=$(cat "$T/each/$u.is"); if [ "$is" = $want ]; then ok; else no "$1: $u should be $want, is $is"; fi
  done
}
each "with no record" all
for u in $all; do echo "$u"; done | xargs -P 4 -I{} sh -c 'echo "ok   {} fine" | sh scripts/green.sh write "$(sh scripts/green.sh key {})" {}'
each "nothing changed" none
# change <file> <the units that must run>: exactly those, and all are kept when the file is as it was
change() {
  f=$1; old=$(cat "$f"); echo two >>"$f"
  each "changed $f" "$2"
  printf '%s\n' "$old" >"$f"
}
change docs/a.md "docs misc"
change README.md "docs misc"
change scripts/ship.sh "docs misc"
noncore=$(echo $all | sed "s/ memsafe / /")
change std/a.ei "$noncore"
change core/a.c all
change compiler/main.ei "$noncore"
change VERSION all
change scripts/verify.sh all
readers="compiler driver safety sanfuzz seed docs misc selfhost"
change tests/std/a.ei "$readers std"
change tests/core/a.ei "$readers core"
change tests/core/a.c "core docs misc"
change tests/cbmc/a.c "memsafe docs misc"
change scripts/side-by-side.sh "core memsafe docs misc"
change tests/pkg/a.sh "$readers pkg"
change tests/run/a.ei "$readers gcc tsan clang-20-quick"
change install.sh "$readers eider"
change ../eider-http/a.ei "tool-http"
change ../eider-logging/a.ei "tool-http"
change ../eider-toml/a.ei "tool-toml"
# a file nobody listed, not committed: an input of every unit
echo x >new.txt; each "a new file" all; rm new.txt
each "as at the start" none
# a file that goes
mv std/a.ei "$T/a.ei"; runs std "a file removed"; mv "$T/a.ei" std/a.ei
# settings and tools
EIDER_CFLAGS=-O3 runs std "EIDER_CFLAGS"
CC=false runs std "another C compiler"
VERIFY_ALL=1 runs std "VERIFY_ALL=1"
EIDER_CACHE=/x VERIFY_JOBS=3 kept std "a job count and a cache directory"
# with the sanitizers counts without them, not the other way round
EIDER_SANITIZERS=0 kept core "a sanitizer run for a plain one"
rm -rf target/green
export EIDER_SANITIZERS=0; pass core; kept core "a plain run for a plain one"; unset EIDER_SANITIZERS
runs core "a plain run for a sanitizer run"
# the full matrix counts for the quick one, not the other way round
pass clang-20; k=$(g key clang-20-quick); if g show "$k" | grep -q "^reused clang-20: "; then ok; else no "the full matrix for the quick one"; fi
rm -rf target/green; pass clang-20-quick; runs clang-20 "the quick matrix for the full one"
# what is not recorded: a failure, a skip, nothing, inputs that changed during the run
for l in "FAIL std x" "skip std: no clang" "     skip thread sanitizer" "nothing"; do
  { [ "$l" = nothing ] || echo "ok   std fine"; echo "$l"; } | g write "$(g key std)" std; runs std "after \`$l\`"
done
k=$(g key std); echo two >>std/a.ei; echo "ok   std fine" | g write "$k" std; runs std "changed while it ran"; echo one >std/a.ei; runs std "changed while it ran, and back"
# the reason
pass std; echo two >>tests/std/a.ei
case $(g why std) in *"changed since its last green run: tests/std/a.ei") ok ;; *) no "why std: $(g why std)" ;; esac
[ $fail = 0 ] && echo "ok   green: $n checks: a record is reused for the same inputs only, and a change runs what it can affect"
exit $fail
