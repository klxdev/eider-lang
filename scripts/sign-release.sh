#!/bin/sh
# Sign and publish a draft release (docs/site/tooling/releases.md, "Signing in GitHub"; decision C937).
#
#   sh scripts/sign-release.sh <version> [--dry-run]
#
# The second half of a release made with `publish.sh --unsigned`: that left a draft release
# v<version> on GitHub with every file but the signatures. This script, run by the workflow
# "Sign release" (.github/workflows/sign-release.yml) from a checkout of the tag:
# 1. Checks: the checkout is the tag v<version>, VERSION says so, and the tagged commit is on
#    origin/main; the release exists and is a draft.
# 2. Downloads the draft's files and checks them: every line of SHA256SUMS matches its file, and
#    there is no file SHA256SUMS does not list (but itself and QUALIFICATION.txt), and no
#    signature yet.
# 3. Checks that the secret key ($EIDER_RELEASE_KEY, a file) is the key of
#    packages/eider/release.pub, then signs SHA256SUMS, and QUALIFICATION.txt when the release
#    has one, with minisign in the legacy format `eider` and install.sh read (`Ed`: Ed25519 over
#    the file), with publish.sh's trusted comments, and verifies both with release.pub.
# 4. Installs the release from the downloaded files with the release's own eider into a
#    scratch EIDER_HOME (which checks the signature the way a user's eider does), and runs a
#    program with it when clang is there.
# 5. Unless --dry-run: uploads the signatures and publishes the release (no longer a draft).
# Needs minisign 0.11 or newer, gh (GH_TOKEN with contents: write), sha256sum, git.
# EIDER_PUBLISH_REPO names another repository; EIDER_SIGN_DIR a directory that already holds
# the files (then nothing is downloaded: for trying the script).
cd "$(dirname "$0")/.." || exit 1
die() { echo "sign-release: $*" >&2; exit 1; }
want=
dry=
for a in "$@"; do
  case $a in
    --dry-run) dry=1 ;;
    -*) die "unknown option $a (--dry-run)" ;;
    *) [ -z "$want" ] || die "one version only"; want=${a#v} ;;
  esac
done
[ -n "$want" ] || { echo "usage: sh scripts/sign-release.sh <version> [--dry-run]" >&2; exit 2; }
case $want in *[!0-9.]*|"") die "\`$want\` is not a version (like 0.9.0)" ;; esac
REPO=${EIDER_PUBLISH_REPO:-klxdev/eider-lang}
key=${EIDER_RELEASE_KEY:-}
[ -n "$key" ] && [ -f "$key" ] || die "EIDER_RELEASE_KEY must name the secret key file"
command -v minisign >/dev/null || die "needs minisign"
pub=packages/eider/release.pub
line=$(sed -n 2p "$pub")
id=$(sed -n '1s/.*minisign public key //p' "$pub")
[ -n "$line" ] && [ -n "$id" ] || die "$pub is not a minisign public key file"

# ---- 1. the checkout, the tag, the release
V=$(tr -d ' \n' < VERSION)
[ "$V" = "$want" ] || die "VERSION in this checkout is $V, not $want: check out the tag v$want"
head=$(git rev-parse HEAD)
if [ -z "${EIDER_SIGN_DIR:-}" ]; then
  [ "$(git rev-parse -q --verify "refs/tags/v$V^{commit}")" = "$head" ] || die "this checkout is not the tag v$V"
  git merge-base --is-ancestor "$head" origin/main || die "the tag v$V ($head) is not a commit of origin/main"
  command -v gh >/dev/null || die "needs gh"
  [ "$(gh release view "v$V" --repo "$REPO" --json isDraft --jq .isDraft)" = true ] || die "there is no draft release v$V on $REPO (publish.sh --unsigned makes it; a published release is not signed again)"
fi

# ---- 2. the files
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
A=$W/assets/v$V
mkdir -p "$A"
if [ -n "${EIDER_SIGN_DIR:-}" ]; then
  cp "$EIDER_SIGN_DIR"/* "$A/" || die "cannot copy $EIDER_SIGN_DIR"
else
  gh release download "v$V" --repo "$REPO" --dir "$A" || die "cannot download the files of v$V"
fi
[ -f "$A/SHA256SUMS" ] || die "the release has no SHA256SUMS"
ls "$A" | grep -q '\.minisig$' && die "the release has a signature already: $(ls "$A" | grep '\.minisig$' | tr '\n' ' ')"
(cd "$A" && sha256sum --check --strict --quiet SHA256SUMS) || die "a file does not match SHA256SUMS"
for f in $(ls "$A"); do
  case $f in SHA256SUMS|QUALIFICATION.txt) continue ;; esac
  grep -q "  $f\$" "$A/SHA256SUMS" || die "the release has a file SHA256SUMS does not list: $f"
done
grep -q "^commit = \"$head\"" "$A/RELEASE.toml" || die "RELEASE.toml is not for the tagged commit $head"
grep -q "^release_key = \"$id\"" "$A/RELEASE.toml" || die "RELEASE.toml names another release key than $pub ($id)"
echo "sign-release: v$V: $(grep -c . "$A/SHA256SUMS") files match SHA256SUMS; commit $head"

# ---- 3. the key, the signatures
minisign -R -s "$key" -p "$W/key.pub" < /dev/null > /dev/null 2>&1 || die "cannot read the secret key (it must be an unencrypted minisign key)"
[ "$(sed -n 2p "$W/key.pub")" = "$line" ] || die "the secret key is not the key of $pub ($id)"
tab=$(printf '\t')
sign() { # sign <file name in $A>
  minisign -S -l -s "$key" -m "$A/$1" -x "$A/$1.minisig" \
    -t "timestamp:$(date +%s)${tab}file:$1${tab}release:eider $V" \
    -c "signature from the Eider release key $id" < /dev/null > /dev/null || die "signing $1 failed"
  minisign -V -q -p "$pub" -m "$A/$1" -x "$A/$1.minisig" || die "the signature of $1 does not verify with $pub"
  # legacy `Ed` (Ed25519 over the file), not the prehashed `ED` that eider and install.sh refuse
  case $(sed -n 2p "$A/$1.minisig") in RW*) ;; *) die "minisign wrote a prehashed signature for $1: it needs -l (minisign 0.11 or newer)" ;; esac
  echo "sign-release: signed $1 ($1.minisig, key $id)"
}
sign SHA256SUMS
sigs="$A/SHA256SUMS.minisig"
if [ -f "$A/QUALIFICATION.txt" ]; then
  sign QUALIFICATION.txt
  sigs="$sigs $A/QUALIFICATION.txt.minisig"
fi

# ---- 4. install the release with its own eider
arch=$(uname -m); case $arch in amd64) arch=x86_64 ;; arm64) arch=aarch64 ;; esac
eider=$A/eider-$V-linux-$arch
if [ -f "$eider" ]; then
  chmod +x "$eider"
  EIDER_HOME=$W/home EIDER_RELEASES=file://$W/assets "$eider" toolchain install "$V" || die "the release's eider could not install the signed release"
  echo "sign-release: the release's own eider checked the signature and installed $V"
  if command -v clang >/dev/null; then
    printf 'fn main() uses io {\n    print("published")\n}\n' > "$W/p.ei"
    got=$(cd "$W" && env -u EIDER_TOOLCHAIN -u EIDER_ROOT EIDER_HOME=$W/home EIDER_CACHE=off "$eider" run p.ei 2>&1) || true
    [ "$got" = published ] || die "the installed release did not run a program: $got"
    echo "sign-release: the installed release ran a program"
  fi
else
  die "the release has no eider for linux-$arch: the signature cannot be checked the way a user's eider checks it"
fi

# ---- 5. upload, publish
if [ -n "$dry" ] || [ -n "${EIDER_SIGN_DIR:-}" ]; then
  echo "sign-release: dry run: not uploading $(echo $sigs | wc -w | tr -d ' ') signature(s), not publishing v$V"
  exit 0
fi
# shellcheck disable=SC2086
gh release upload "v$V" --repo "$REPO" $sigs || die "uploading the signatures failed (the release is still a draft; run again)"
gh release edit "v$V" --repo "$REPO" --draft=false --latest || die "the signatures are uploaded, but publishing the draft failed: gh release edit v$V --repo $REPO --draft=false"
echo "sign-release: released v$V on $REPO, signed with $id"
