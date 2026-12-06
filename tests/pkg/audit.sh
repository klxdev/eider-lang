#!/bin/sh
# End-to-end test of `eider-pkg audit` and `eider-pkg vet` (docs/site/tooling/eider-pkg.md,
# "Advisories" and "Audit records"). No network: the git package is a local repository
# fetched through a file:// URL, the store is a fresh $EIDER_HOME, and the advisories are
# the OSV files of tests/pkg/advisories. Prints `ok   <step>` or `FAIL <step>` plus a diff.
# EIDERC=<binary> names the compiler (it needs the `reach` command: compiler/reach.ei;
# default target/eiderc-next, as tests/pkg/run.sh builds it), EIDER_PKG=<binary> an
# eider-pkg that is already built (default: scripts/eider-pkg builds target/eider-pkg).
cd "$(dirname "$0")/../.." || exit 1
R=$(pwd)
T="$R/target/tmp/audittest"
rm -rf "$T"
mkdir -p "$T/repos" "$T/home"
EC=${EIDERC:-$R/target/eiderc-next}
[ -x "$EC" ] || { echo "FAIL audit: no compiler at $EC"; exit 1; }
if [ -n "$EIDER_PKG" ]; then
  PKG=$EIDER_PKG
else
  scripts/eider-pkg >/dev/null 2>&1
  PKG="$R/target/eider-pkg"
fi
[ -x "$PKG" ] || { echo "FAIL audit: no eider-pkg at $PKG"; exit 1; }
unset EIDER_ADVISORIES
EIDER_HOME="$T/home"; EIDER_CACHE=off; EIDERC=$EC; EIDER_ROOT=${EIDER_ROOT:-$R}
export EIDER_HOME EIDER_CACHE EIDERC EIDER_ROOT
GIT_CONFIG_GLOBAL=/dev/null; GIT_CONFIG_NOSYSTEM=1; export GIT_CONFIG_GLOBAL GIT_CONFIG_NOSYSTEM
GIT_AUTHOR_NAME=t; GIT_AUTHOR_EMAIL=t@example.com; GIT_COMMITTER_NAME=t; GIT_COMMITTER_EMAIL=t@example.com
GIT_AUTHOR_DATE="2026-01-01T00:00:00Z"; GIT_COMMITTER_DATE="2026-01-01T00:00:00Z"
export GIT_AUTHOR_NAME GIT_AUTHOR_EMAIL GIT_COMMITTER_NAME GIT_COMMITTER_EMAIL GIT_AUTHOR_DATE GIT_COMMITTER_DATE

fail=0
# check <step> <expected> <got>: compare after replacing $T with <T> and hashes with <hash>
check() {
  got=$(printf '%s\n' "$3" | sed -e "s|$T|<T>|g" -e 's/sha256-[0-9a-f]\{64\}/sha256-<hash>/g')
  if [ "$got" = "$2" ]; then echo "ok   $1"; else echo "FAIL $1"; printf '%s\n' "$2" > "$T/exp"; printf '%s\n' "$got" | diff "$T/exp" - | head -20; fail=1; fi
}
# pkg <project> <args...>: run eider-pkg in a project; output plus `exit N`
pkg() { p=$1; shift; "$PKG" -C "$T/$p" "$@" 2>&1; echo "exit $?"; }
ADV="$R/tests/pkg/advisories"
# db <name> <ids...>: a database directory holding those advisories of tests/pkg/advisories
db() { d="$T/db-$1"; shift; mkdir -p "$d"; for n in "$@"; do cp "$ADV/EIDER-2026-000$n.json" "$d/"; done; }

# ---- fixtures: jsonx (a git package, 1.2.0), httpx (a path package, 0.3.1, uses io), and
# app, whose program calls jsonx.parse and httpx.version, and loads httpx.server without
# calling its listen

mkdir -p "$T/repos/jsonx"
git -C "$T/repos/jsonx" init -q -b main
printf '[package]\nname = "jsonx"\nversion = "1.2.0"\n' > "$T/repos/jsonx/eider.toml"
printf 'pub fn parse(n: i64) -> i64 { depth(n) }\n\nfn depth(n: i64) -> i64 { n + 1 }\n\npub fn unused() -> i64 { 0 }\n' > "$T/repos/jsonx/jsonx.ei"
git -C "$T/repos/jsonx" add -A
git -C "$T/repos/jsonx" commit -q -m v1.2.0
git -C "$T/repos/jsonx" tag v1.2.0

mkdir -p "$T/httpx"
printf '[package]\nname = "httpx"\nversion = "0.3.1"\n' > "$T/httpx/eider.toml"
printf 'pub fn version() -> i64 { 3 }\n' > "$T/httpx/httpx.ei"
printf 'import core.sys\nimport std.io\n\npub fn listen() uses io { io.outln(sys.lit("listening")) }\n\npub fn port() -> i64 { 8080 }\n' > "$T/httpx/server.ei"

mkdir -p "$T/app"
printf '[package]\nname = "app"\nversion = "0.1.0"\nmain = "main.ei"\n' > "$T/app/eider.toml"
printf 'import std.io\nimport jsonx\nimport httpx\nimport httpx.server\n\nfn main() uses io {\n    print(jsonx.parse(1) + httpx.version() + server.port())\n}\n' > "$T/app/main.ei"
check "add the git package" "added jsonx 1.2.0 — it uses nothing
locked 1 package(s)
exit 0" "$(pkg app add jsonx --git "file://$T/repos/jsonx" --version 1.2.0)"
check "add the path package" "added httpx 0.3.1 — it uses: io (granted)
locked 2 package(s)
exit 0" "$(pkg app add httpx --path ../httpx)"
check "the program runs" "8085" "$(cd "$T/app" && "$EC" run main.ei 2>&1)"

# ---- eiderc reach: what the program reaches from main

check "eiderc reach lists the reached functions of the packages" "httpx.server.port
httpx.version
jsonx.depth
jsonx.parse
main" "$(cd "$T/app" && "$EC" reach main.ei 2>&1 | grep -v '^core\.' | grep -v '^std\.' | LC_ALL=C sort)"

# ---- audit

check "audit: no database" "eider-pkg: no advisory database at <T>/home/advisories (put OSV .json files there, or pass --db <dir>, or set EIDER_ADVISORIES; nothing is downloaded)
exit 2" "$(pkg app audit)"
check "audit: --db names no directory" "eider-pkg: no advisory database at <T>/app/nowhere (--db names a directory of OSV .json files)
exit 2" "$(pkg app audit --db nowhere)"
check "audit: unknown option" "eider-pkg: usage: eider-pkg [-C dir] audit [--db <dir>] [--json]
exit 2" "$(pkg app audit --fast)"

# 4: jsonx 1.0.0 up to 1.2.0 (the locked 1.2.0 is fixed), and httpx of another ecosystem;
# 5: withdrawn
db clean 4 5
check "audit: nothing matches (fixed version, other ecosystem, withdrawn)" "audited 2 package(s) against 1 advisories: nothing found
exit 0" "$(pkg app audit --db "$T/db-clean")"

# 2: httpx 0.3.0 to 0.3.5, function httpx.server.listen, which the program loads but never calls
db present 2 4
check "audit: present, not reachable" "EIDER-2026-0002 httpx 0.3.1: present, not reachable
  summary: httpx.server.listen accepts a request line of any length
  fixed in: no fixed version listed
  the program does not reach: httpx.server.listen
audited 2 package(s) against 2 advisories: 0 reachable, 1 present but not reachable
exit 0" "$(pkg app audit --db "$T/db-present")"

# 1: jsonx before 1.2.4, function jsonx.parse, which main calls; 3: httpx 0.3.1 by the
# versions list, no functions
db all 1 2 3 4 5
check "audit: reachable" "EIDER-2026-0001 jsonx 1.2.0: reachable
  summary: jsonx.parse overflows the stack on deeply nested arrays
  fixed in: 1.2.4
  the program reaches: jsonx.parse
EIDER-2026-0002 httpx 0.3.1: present, not reachable
  summary: httpx.server.listen accepts a request line of any length
  fixed in: no fixed version listed
  the program does not reach: httpx.server.listen
EIDER-2026-0003 httpx 0.3.1: reachable
  summary: httpx 0.3.1 was published with a debug key
  fixed in: no fixed version listed
  the advisory names no functions, so it counts as reachable
audited 2 package(s) against 4 advisories: 2 reachable, 1 present but not reachable
exit 1" "$(pkg app audit --db "$T/db-all")"
check "audit --json" '{"id":"EIDER-2026-0001","package":"jsonx","version":"1.2.0","summary":"jsonx.parse overflows the stack on deeply nested arrays","fixed":"1.2.4","reachable":true,"functions":["jsonx.parse"],"reached":["jsonx.parse"]}
{"id":"EIDER-2026-0002","package":"httpx","version":"0.3.1","summary":"httpx.server.listen accepts a request line of any length","fixed":null,"reachable":false,"functions":["httpx.server.listen"],"reached":[]}
{"id":"EIDER-2026-0003","package":"httpx","version":"0.3.1","summary":"httpx 0.3.1 was published with a debug key","fixed":null,"reachable":true,"functions":[],"reached":[]}
exit 1' "$(pkg app audit --json --db "$T/db-all")"

# the database by environment: $EIDER_ADVISORIES, then $EIDER_HOME/advisories
check "audit: EIDER_ADVISORIES" "audited 2 package(s) against 1 advisories: nothing found
exit 0" "$(EIDER_ADVISORIES="$T/db-clean" pkg app audit)"
mkdir -p "$T/home/advisories/2026"
cp "$ADV/EIDER-2026-0003.json" "$T/home/advisories/2026/"
check "audit: EIDER_HOME/advisories, files in subdirectories" "EIDER-2026-0003 httpx 0.3.1: reachable
  summary: httpx 0.3.1 was published with a debug key
  fixed in: no fixed version listed
  the advisory names no functions, so it counts as reachable
audited 2 package(s) against 1 advisories: 1 reachable, 0 present but not reachable
exit 1" "$(pkg app audit)"
rm -rf "$T/home/advisories"

# once the program calls listen, 2 is reachable too
cp "$T/app/main.ei" "$T/main.keep"
printf 'import std.io\nimport httpx.server\n\nfn main() uses io {\n    let f = || server.listen()\n    f()\n}\n' > "$T/app/main.ei"
check "audit: reachable through a closure; jsonx.parse no longer reached" "EIDER-2026-0001 jsonx 1.2.0: present, not reachable
  summary: jsonx.parse overflows the stack on deeply nested arrays
  fixed in: 1.2.4
  the program does not reach: jsonx.parse
EIDER-2026-0002 httpx 0.3.1: reachable
  summary: httpx.server.listen accepts a request line of any length
  fixed in: no fixed version listed
  the program reaches: httpx.server.listen
audited 2 package(s) against 2 advisories: 1 reachable, 1 present but not reachable
exit 1" "$(db two 1 2; pkg app audit --db "$T/db-two")"

# a program that does not compile: nothing can be ruled out
printf 'fn main() { nothing() }\n' > "$T/app/main.ei"
check "audit: the program does not compile, so every match counts" "eider-pkg: note: cannot tell what the program reaches (\`$EC reach main.ei\` failed: error[E0112]: unknown function \`nothing\`); every matching advisory counts as reachable
EIDER-2026-0002 httpx 0.3.1: reachable
  summary: httpx.server.listen accepts a request line of any length
  fixed in: no fixed version listed
  affected functions: httpx.server.listen
audited 2 package(s) against 2 advisories: 1 reachable, 0 present but not reachable
exit 1" "$(pkg app audit --db "$T/db-present")"
cp "$T/main.keep" "$T/app/main.ei"

mkdir -p "$T/db-bad"
printf '{"id": "EIDER-2026-0009",\n "affected": [\n' > "$T/db-bad/broken.json"
check "audit: a file that is not an advisory" "eider-pkg: <T>/db-bad/broken.json: not an OSV advisory: line 3: expected a value
exit 2" "$(pkg app audit --db "$T/db-bad")"
mkdir -p "$T/empty"
printf '[package]\nname = "empty"\nversion = "0.1.0"\n' > "$T/empty/eider.toml"
check "audit: no eider.lock" "eider-pkg: no eider.lock here: run \`eider-pkg fetch\` first (audit checks the locked versions)
exit 2" "$(pkg empty audit --db "$T/db-all")"

# ---- vet

check "vet: no records" "unvetted: httpx 0.3.1: no audit record
unvetted: jsonx 1.2.0: no audit record
vetted 0 of 2 package(s); 2 unvetted (after an audit: eider-pkg vet certify <package> --who <name>)
exit 1" "$(pkg app vet)"
check "vet certify: --who is required" "eider-pkg: certify needs --who <text>: the person or team that audited the package
exit 2" "$(pkg app vet certify jsonx)"
check "vet certify: not a locked package" "eider-pkg: \`nosuch\` is not in eider.lock (run \`eider-pkg fetch\`, or check the name with \`eider-pkg tree\`)
exit 2" "$(pkg app vet certify nosuch --who t)"
check "vet: unknown subcommand" "eider-pkg: usage: eider-pkg [-C dir] vet | vet certify <package> --who <text> [--criteria <text>] [--notes <text>]
exit 2" "$(pkg app vet approve jsonx)"
check "vet certify the git package" "certified jsonx 1.2.0 (safe-to-deploy; uses: nothing) in supply-chain/audits.toml
exit 0" "$(pkg app vet certify jsonx --who "Ada <ada@example.com>")"
check "vet: one of two" "unvetted: httpx 0.3.1: no audit record
vetted 1 of 2 package(s); 1 unvetted (after an audit: eider-pkg vet certify <package> --who <name>)
exit 1" "$(pkg app vet)"
check "vet certify the path package, with criteria and notes" "certified httpx 0.3.1 (safe-to-run; uses: io) in supply-chain/audits.toml
exit 0" "$(pkg app vet certify httpx --who "Ada <ada@example.com>" --criteria safe-to-run --notes 'read server.ei; "listen" only prints')"
check "the records" '# Audit records for this project'"'"'s dependencies: `eider-pkg vet` checks them,
# `eider-pkg vet certify` adds one.

[[audits.jsonx]]
version = "1.2.0"
hash = "sha256-<hash>"
criteria = "safe-to-deploy"
uses = []
who = "Ada <ada@example.com>"

[[audits.httpx]]
version = "0.3.1"
hash = "sha256-<hash>"
criteria = "safe-to-run"
uses = ["io"]
who = "Ada <ada@example.com>"
notes = "read server.ei; \"listen\" only prints"' "$(cat "$T/app/supply-chain/audits.toml")"
# (compared unmasked: check hides hashes)
if [ "$(grep '^hash' "$T/app/eider.lock")" = "$(grep -A2 'audits.jsonx' "$T/app/supply-chain/audits.toml" | grep '^hash')" ]; then echo "ok   the record of a git package carries the hash of eider.lock"; else echo "FAIL the record of a git package carries the hash of eider.lock"; fail=1; fi
check "vet: all vetted" "vetted 2 package(s)
exit 0" "$(pkg app vet)"
check "vet certify again" "httpx 0.3.1 is already certified in supply-chain/audits.toml
exit 0" "$(pkg app vet certify httpx --who t)"

# a grant that grew since the audit
check "grant net" "httpx: uses = [\"io\", \"net\"] (granted net)
exit 0" "$(pkg app grant httpx net)"
check "vet: a granted capability was not audited" "unvetted: httpx 0.3.1: granted capability net was not part of the audit, which covers: io
vetted 1 of 2 package(s); 1 unvetted (after an audit: eider-pkg vet certify <package> --who <name>)
exit 1" "$(pkg app vet)"
pkg app revoke httpx net >/dev/null
check "vet: the grant is back inside the audit" "vetted 2 package(s)
exit 0" "$(pkg app vet)"

# the content of a path package changed since the audit
cp "$T/httpx/server.ei" "$T/server.keep"
printf '\npub fn extra() -> i64 { 1 }\n' >> "$T/httpx/server.ei"
check "vet: hash differs" "unvetted: httpx 0.3.1: hash differs from the audited one: audited sha256-<hash>, locked sha256-<hash>
vetted 1 of 2 package(s); 1 unvetted (after an audit: eider-pkg vet certify <package> --who <name>)
exit 1" "$(pkg app vet)"
cp "$T/server.keep" "$T/httpx/server.ei"

# only another version has a record
cp "$T/app/supply-chain/audits.toml" "$T/audits.keep"
sed 's/^version = "1.2.0"/version = "1.1.0"/' "$T/audits.keep" > "$T/app/supply-chain/audits.toml"
check "vet: other version audited" "unvetted: jsonx 1.2.0: other version audited: 1.1.0
vetted 1 of 2 package(s); 1 unvetted (after an audit: eider-pkg vet certify <package> --who <name>)
exit 1" "$(pkg app vet)"

# imports: the records move to another project's file; this project keeps httpx's
mkdir -p "$T/acme/supply-chain"
sed -n '/audits.jsonx/,/^who/p' "$T/audits.keep" > "$T/acme/supply-chain/audits.toml"
{ sed -n '/audits.httpx/,$p' "$T/audits.keep"; printf '\n[imports.acme]\npath = "../../acme/supply-chain/audits.toml"\n'; } > "$T/app/supply-chain/audits.toml"
check "vet: a record from an import" "vetted 2 package(s) (1 by this project's audits, 1 by import acme)
exit 0" "$(pkg app vet)"
sed 's/^version = "1.2.0"/version = "1.1.0"/' "$T/acme/supply-chain/audits.toml" > "$T/acme/tmp" && mv "$T/acme/tmp" "$T/acme/supply-chain/audits.toml"
check "vet: the reason names the import" "unvetted: jsonx 1.2.0: other version audited: 1.1.0 (import acme)
vetted 1 of 2 package(s); 1 unvetted (after an audit: eider-pkg vet certify <package> --who <name>)
exit 1" "$(pkg app vet)"
rm "$T/acme/supply-chain/audits.toml"
check "vet: an import that is not there" "eider-pkg: <T>/app/supply-chain/audits.toml: [imports.acme]: no file at <T>/acme/supply-chain/audits.toml
exit 2" "$(pkg app vet)"
printf '\n[imports.web]\nurl = "https://example.com/audits.toml"\n' > "$T/app/supply-chain/audits.toml"
check "vet: an import by URL is not provided" "eider-pkg: <T>/app/supply-chain/audits.toml: [imports.web] needs \`path = \"<file>\"\` (another audits.toml on this machine; an import by URL is not provided yet)
exit 2" "$(pkg app vet)"
printf '[[audits.jsonx]]\nversion = "1.2.0"\nwho = "t"\n' > "$T/app/supply-chain/audits.toml"
check "vet: a record without a hash" "eider-pkg: <T>/app/supply-chain/audits.toml: record 1 of [[audits.jsonx]] has no \`hash\`
exit 2" "$(pkg app vet)"

exit $fail
