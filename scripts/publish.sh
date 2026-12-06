#!/bin/sh
# Publish a release of Eider on GitHub (docs/site/tooling/releases.md, "Publishing").
#
#   sh scripts/publish.sh <version> [--dry-run] [--skip-verify] [--unsigned]
#
# --unsigned is for a machine that does not hold the release key (the usual case: the key is a
# secret of the GitHub environment `release`, decision C937). Steps 1 and 2 run as below without
# the key; step 3 is left out; step 4 creates the release as a *draft* without SHA256SUMS.minisig.
# The workflow "Sign release" (.github/workflows/sign-release.yml, scripts/sign-release.sh) then
# checks the draft's files, signs, runs step 3's install check and publishes the release.
#
# 1. Checks: <version> is VERSION; the eider-lang tree is clean (no uncommitted or untracked
#    files); CHANGELOG.md has a `## <version>` section; the release key exists
#    ($EIDER_RELEASE_KEY, default ~/.config/eider/release.key, mode 0600) and is the key
#    embedded in eider (packages/eider/release_key.ei) and install.sh; the tag v<version>
#    doesn't exist yet (or is at HEAD, from an interrupted run).
# 2. Runs scripts/release.sh, which checks the versions, the siblings and the CHANGELOGs,
#    runs scripts/verify.sh (it must be ALL GREEN) and selfhost, and builds the release's
#    files in target/release/assets/v<version>/.
# 3. Signs SHA256SUMS: SHA256SUMS.minisig, a minisign signature (legacy `Ed`) whose trusted
#    comment is `timestamp:<unix time>	file:SHA256SUMS	release:eider <version>`; checks it
#    with eider-sign, then installs the release from the assets directory into a scratch
#    EIDER_HOME with the release's own eider (EIDER_RELEASES=file://...) and runs a program.
# 4. Unless --dry-run: tags v<version> (annotated) in eider-lang at HEAD, pushes the tag to
#    origin, and creates the GitHub release on klxdev/eider-lang (`gh release create
#    v<version> --verify-tag`, notes from CHANGELOG.md's section) with every file of the
#    assets directory. The repository is private, so the release is visible only to those
#    with access to it. The siblings (eider-analyzer, tree-sitter-eider, eider-profiler) keep
#    their own versions: RELEASE.toml records their commits, and release.sh prints the
#    commands to tag them.
# --dry-run does everything but step 4, and prints what step 4 would run.
# --skip-verify (only with --dry-run) passes --skip-verify to release.sh: a quick try.
cd "$(dirname "$0")/.." || exit 1
die() { echo "publish: $*" >&2; exit 1; }
want=
dry=
skip=
allow=
unsigned=
for a in "$@"; do
  case $a in
    --dry-run) dry=1 ;;
    --skip-verify) skip=--skip-verify ;;
    --allow-skipped-legs) allow=--allow-skipped-legs ;;
    --unsigned) unsigned=1 ;;
    -*) die "unknown option $a (--dry-run, --skip-verify, --allow-skipped-legs, --unsigned)" ;;
    *) [ -z "$want" ] || die "one version only"; want=${a#v} ;;
  esac
done
[ -n "$want" ] || { echo "usage: sh scripts/publish.sh <version> [--dry-run] [--skip-verify] [--allow-skipped-legs]" >&2; exit 2; }
[ -n "$skip" ] && [ -z "$dry" ] && die "--skip-verify is only for --dry-run: a published release is verified"
REPO=${EIDER_PUBLISH_REPO:-klxdev/eider-lang}
V=$(tr -d ' \n' < VERSION)
[ "$want" = "$V" ] || die "VERSION is $V, not $want (scripts/version.sh bump, then commit)"
[ -z "$(git status --porcelain)" ] || { git status --short | head -10 >&2; die "the tree is not clean: commit or remove these first"; }
grep -q "^## $V\$" CHANGELOG.md || die "CHANGELOG.md has no \`## $V\` section"
key=${EIDER_RELEASE_KEY:-${XDG_CONFIG_HOME:-$HOME/.config}/eider/release.key}
if [ -z "$unsigned" ]; then
  [ -f "$key" ] || die "no release key at $key (--unsigned publishes a draft for the Sign release workflow to sign; EIDER_RELEASE_KEY names another key file)"
  perm=$(stat -c %a "$key" 2>/dev/null || stat -f %Lp "$key")
  [ "$perm" = 600 ] || die "$key has mode $perm; it must be 600"
fi
head=$(git rev-parse HEAD)
if git rev-parse -q --verify "refs/tags/v$V" >/dev/null; then
  [ "$(git rev-parse "v$V^{commit}")" = "$head" ] || die "the tag v$V exists at another commit"
fi

# ---- 2. the release's files (release.sh: versions, siblings, verify, selfhost, binaries)
sh scripts/eider --build-only || die "cannot build target/eider-sign"
if [ -z "$unsigned" ]; then
  "target/eider-sign" pubkey "$key" > target/publish-key.pub || die "cannot read the release key $key"
else
  cp packages/eider/release.pub target/publish-key.pub
fi
line=$(sed -n 2p target/publish-key.pub)
id=$(sed -n '1s/.*minisign public key //p' target/publish-key.pub)
grep -q "PUBLIC_KEY: str = \"$line\"" packages/eider/release_key.ei || die "the key is not the one embedded in packages/eider/release_key.ei (sh scripts/release-key.sh --embed, then commit)"
grep -q "^EIDER_PUBKEY=$line\$" install.sh || die "the key is not the one in install.sh (sh scripts/release-key.sh --embed, then commit)"
echo "publish: release key $id${unsigned:+ (not on this machine: the Sign release workflow signs)}"
sh scripts/release.sh $skip $allow || die "scripts/release.sh failed"
A=target/release/assets/v$V
[ -f "$A/SHA256SUMS" ] || die "release.sh wrote no $A/SHA256SUMS"
grep -q "^verified = true" target/release/eider-$V/RELEASE.toml || [ -n "$skip" ] || die "RELEASE.toml does not say verified = true"

# ---- 3. sign, check the signature, install the release and run a program with it
tab=$(printf '\t')
if [ -z "$unsigned" ]; then
  trusted="timestamp:$(date +%s)${tab}file:SHA256SUMS${tab}release:eider $V"
  target/eider-sign sign "$key" "$A/SHA256SUMS" "$trusted" "signature from the Eider release key $id" || die "signing failed"
  target/eider-sign verify packages/eider/release.pub "$A/SHA256SUMS" >/dev/null || die "the signature does not verify with packages/eider/release.pub"
  echo "publish: signed $A/SHA256SUMS (SHA256SUMS.minisig, key $id)"
  arch=$(uname -m); case $arch in amd64) arch=x86_64 ;; arm64) arch=aarch64 ;; esac
  eider=$(pwd -P)/$A/eider-$V-linux-$arch
  if [ -x "$eider" ]; then
    T=$(mktemp -d)
    trap 'rm -rf "$T"' EXIT
    printf 'fn main() uses io {\n    print("published")\n}\n' > "$T/p.ei"
    EIDER_HOME=$T/home EIDER_RELEASES=file://$(pwd)/target/release/assets "$eider" toolchain install "$V" || die "the release's eider could not install the release"
    got=$(cd "$T" && env -u EIDER_TOOLCHAIN -u EIDER_ROOT EIDER_HOME=$T/home EIDER_CACHE=off "$eider" run p.ei 2>&1) || true
    [ "$got" = published ] || die "the installed release did not run a program: $got"
    echo "publish: installed $V from $A with its own eider, and ran a program with it"
  else
    echo "publish: no eider for linux-$arch in the release: the install check is skipped"
  fi
else
  rm -f "$A/SHA256SUMS.minisig" "$A/QUALIFICATION.txt.minisig"
  echo "publish: --unsigned: SHA256SUMS is not signed here"
fi

# ---- 4. the tag, the push, the GitHub release
notes=target/release/notes-$V.md
awk -v v="## $V" '$0 == v { on = 1; next } on && /^## / { exit } on' CHANGELOG.md > "$notes"
if [ -s target/release-skipped-legs.txt ]; then
  { echo; echo "**Verify legs skipped on the publishing machine** (\`--allow-skipped-legs\`; also in RELEASE.toml as \`skipped_legs\`):"; echo; sed 's/^/- /' target/release-skipped-legs.txt; } >> "$notes"
fi
if [ -n "$EIDER_QUALIFICATION" ] && grep -q '^qualification = "qualified"' target/release/eider-$V/RELEASE.toml; then
  # scripts/ship.sh: the record for this commit goes into the release, signed like SHA256SUMS
  cp "$EIDER_QUALIFICATION" "$A/QUALIFICATION.txt"
  if [ -z "$unsigned" ]; then
    target/eider-sign sign "$key" "$A/QUALIFICATION.txt" "timestamp:$(date +%s)${tab}file:QUALIFICATION.txt${tab}release:eider $V" "signature from the Eider release key $id" || die "signing the qualification record failed"
    target/eider-sign verify packages/eider/release.pub "$A/QUALIFICATION.txt" >/dev/null || die "the qualification record's signature does not verify"
  fi
  { echo; echo "**Qualified.** Besides its unit and functional tests, this commit passed qualification (proofs and memory-safety testing, \`scripts/qualify.sh\`): the record is QUALIFICATION.txt, signed with the release key (QUALIFICATION.txt.minisig)."; } >> "$notes"
else
  { echo; echo "**Not yet qualified.** This release passed its unit and functional tests. Proofs and memory-safety testing run separately; no memory-safety claim is made for it until its qualification record is attached."; } >> "$notes"
fi
{ echo; echo "Install: \`sh install.sh\` (needs a GitHub token with access to $REPO), then \`eider toolchain install $V\`. SHA256SUMS is signed with the Eider release key $id (minisign; packages/eider/release.pub)."; } >> "$notes"
files=$(cd "$A" && ls | sort | sed "s|^|$A/|" | tr '\n' ' ')
if [ -n "$dry" ]; then
  echo "publish: --dry-run: not tagging, pushing or creating the release. It would run:"
  echo "  git tag -a v$V $head -m \"Eider $V\""
  echo "  git push origin v$V"
  echo "  gh release create v$V --repo $REPO --verify-tag${unsigned:+ --draft} --title \"Eider $V\" --notes-file $notes \\"
  echo "    $files"
  echo "publish: dry run done: $A"
  exit 0
fi
command -v gh >/dev/null || die "needs gh (the GitHub CLI), logged in with access to $REPO"
gh auth status >/dev/null 2>&1 || die "gh is not logged in (gh auth login)"
gh release view "v$V" --repo "$REPO" >/dev/null 2>&1 && die "the release v$V exists on $REPO already"
git rev-parse -q --verify "refs/tags/v$V" >/dev/null || git tag -a "v$V" "$head" -m "Eider $V" || die "git tag failed"
git push origin "v$V" || die "git push origin v$V failed"
# shellcheck disable=SC2086
gh release create "v$V" --repo "$REPO" --verify-tag ${unsigned:+--draft} --title "Eider $V" --notes-file "$notes" $files || die "gh release create failed (the tag v$V is pushed; rerun after fixing)"
if [ -n "$unsigned" ]; then
  echo "publish: v$V is a draft on $REPO ($(echo $files | wc -w | tr -d ' ') files), not signed and not visible yet."
  echo "publish: to sign and publish it, run the workflow \"Sign release\" with version $V and approve it:"
  echo "  gh workflow run sign-release.yml --repo $REPO --ref main -f version=$V"
else
  echo "publish: released v$V on $REPO ($(echo $files | wc -w | tr -d ' ') files)"
fi
