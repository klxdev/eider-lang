# Versions and releases

Eider has one version number, for the language and everything that ships with it. It lives
in `VERSION` at the root of eider-lang, as `MAJOR.MINOR.PATCH` (`0.1.0`).

## The rule

Every tool shipped with Eider has the language's MAJOR.MINOR, and they are released
together. Each tool has its own PATCH, so a tool can get a fix between releases without
the others changing.

Eider follows semantic versioning before 1.0: while MAJOR is 0, a MINOR release may break
compatibility (a language change, a std API change, a new compiler error for code that
compiled), and a PATCH release doesn't. So `0.1.x` tools work with every `0.1.y` toolchain,
and a `0.2` toolchain needs `0.2` tools.

| Component | Repository | Version | `--version` prints |
|---|---|---|---|
| the language, the compiler `eiderc` | eider-lang | `VERSION` | `eiderc 0.1.0` |
| core and std | eider-lang | `VERSION` | (programs: `import core.version`) |
| `eider-pkg`, the package manager | eider-lang (`packages/pkg`) | `VERSION` | `eider-pkg 0.1.0` |
| `eider-doc`, the docs generator | eider-lang (`packages/doc`) | `VERSION` | `eider-doc 0.1.0` |
| `eider`, the command ([eider](eider.md)) | eider-lang (`packages/eider`) | `VERSION` | `eider 0.1.0` |
| the language server | eider-analyzer | its `VERSION` | `eider-analyzer 0.1.0 (eider 0.1.0)` |
| the tree-sitter grammar | tree-sitter-eider | its `VERSION` | (no binary) |
| the profiler | eider-profiler | its `VERSION` | `eider-profiler 0.1.0` |

Library packages keep their own `version` in their `eider.toml`, and eider-pkg selects them
by that version. The libraries and frameworks in repositories of their own (eider-toml,
eider-json, eider-markdown, eider-logging, eider-command, eider-http, eider-rpc, eider-openapi, eider-compression, eider-tls, eider-postgres, eider-sql, eider-tracing, eider-kv, eider-auth, eider-template) follow the tools' rule
until 1.0: their MAJOR.MINOR is the toolchain's, their PATCH their own, so `scripts/version.sh
check-siblings` and `bump` treat them as siblings. A package you write needs only
`eider = "<MAJOR.MINOR>"`.

## The version in code

The compiler reads no file to know its version: `core/version.ei` is the Eider copy of
`VERSION`, compiled into eiderc, eider-pkg and eider-doc, and into the seed
(`seed/eiderc.wasm`). A version bump is therefore an ordinary source change followed by a seed
regeneration, and the seed stays reproducible.

Programs can use it too:

```eider
import core.version

fn main() uses io {
    print(version.VERSION)
    print(version.SERIES)
}
```

```output
0.10.9
0.10
```

`version.MAJOR`, `version.MINOR` and `version.PATCH` are the numbers.

## Packages say which toolchain they need

A package's `eider.toml` can say which toolchain it needs:

```toml
[package]
name = "warehouse"
version = "1.4.2"   # the package's own version
eider = "0.10"       # the toolchain it needs: exactly 0.10.x
```

| Form | Accepts |
|---|---|
| `eider = "0.10"` | exactly 0.10.x |
| `eider = ">=0.10"` | 0.10 and every later toolchain |
| `eider = ">=0.10, <0.12"` | from 0.10 up to, not including, 0.12 |
| `eider = ">=0.10.3"` | 0.10.3 and every later toolchain (a floor that names a patch) |
| `eider = ">=0.10.3, <0.12"` | from 0.10.3 up to, not including, 0.12 |

The plain form is one MAJOR.MINOR because a MINOR release may break compatibility before
1.0. A floor (`>=`) is for a package that should keep building as the toolchain moves: it
needs no edit and no new release when a MINOR arrives that does not break it. It is a claim
about toolchains not yet released, so when such a package fails to compile on a newer
toolchain the first error says that the package declares `>=X.Y` and names the toolchain. A
ceiling (`<A.B`) limits the claim to the releases the package was checked on. There are no
other operators.

A floor may name a patch (`>=X.Y.Z`), for a package that needs what a patch release added:
the toolchain's full version is then compared with it, so `">=0.10.3"` refuses 0.10.2 and
accepts 0.10.3, 0.10.4 and every later series. Only a floor may: the plain form is always
one MAJOR.MINOR (`"0.10.3"` is an error) and a ceiling is always `<A.B`. Toolchains 0.10.2
and older do not know the form and refuse it with E0811 ("not a toolchain version or
range"): still an error at the manifest line, which names the value.

The compiler checks the field on every build. A package whose `eider` does not accept the
running toolchain is error E0811:

```text
error[E0811]: package `newer` needs Eider 9.9 (`eider = "9.9"` in <dir>/lib/newer/eider.toml), but this toolchain is 0.10
  --> e0811_toolchain_series.ei:3:1
  |
3 | import lib.newer.newer
  | ^
  help: build it with an Eider 9.9.x toolchain, or port it to 0.10 and set `eider = "0.10"` in <dir>/lib/newer/eider.toml
```

`eider-pkg init` writes the field (the plain form, for the toolchain that ran it), and
eider-pkg checks its form (`"0.1"`, `">=0.1"` or `">=0.1, <0.3"`, the floor with or without
a patch; not `"0.1.0"`). `eider`
runs the newest installed toolchain the field accepts ([eider](eider.md)).
A package without it isn't checked. Every eider.toml in eider-lang has it, and so do the
sibling tools' manifests.

## Checking the versions

```sh
scripts/version.sh                   # every component's version
scripts/version.sh check             # this checkout's copies of VERSION agree
scripts/version.sh check-siblings    # each sibling's VERSION has this MAJOR.MINOR
```

`scripts/verify.sh` runs both. `check` holds these equal to `VERSION`: the constants in
`core/version.ei`; `version` in the eider.toml of core, std, compiler, packages/pkg and
packages/doc; and `eider` (the MAJOR.MINOR, or a range that accepts it) in the eider.toml of core, std, compiler,
packages/* and examples/*. `check-siblings` is part of the tools leg
(`scripts/check-tools.sh`): it reads eider-analyzer's, tree-sitter-eider's and
eider-profiler's `VERSION` (from `EIDER_ANALYZER`, `TREE_SITTER_EIDER`, `EIDER_PROFILER`,
default `../<name>` next to the checkout), fails when one has another MAJOR.MINOR, runs the
sibling's own `scripts/version.sh check` when it has one, and reports each component's
version on one line:

```text
ok   versions: eider-lang 0.1.0, eider-analyzer 0.1.0, tree-sitter-eider 0.1.0, eider-profiler 0.1.0 (same MAJOR.MINOR)
```

A sibling that isn't there is named as absent, not failed.

## Bumping

```sh
scripts/version.sh bump minor                    # 0.1.3 -> 0.2.0, every component
scripts/version.sh bump major                    # 0.4.1 -> 1.0.0, every component
scripts/version.sh bump patch                    # eider-lang only: 0.1.0 -> 0.1.1
scripts/version.sh bump patch eider-analyzer     # one sibling only
```

A MINOR or MAJOR bump moves every component to the new MAJOR.MINOR with PATCH 0, and
rewrites every `eider = "<old MAJOR.MINOR>"` in eider-lang and the siblings (a range is left
as written; `check` and `check-siblings` fail on a ceiling the new MAJOR.MINOR has reached). A PATCH bump
moves one component. The script writes `VERSION` and its copies (in a sibling, through the
sibling's `scripts/version.sh sync`) and commits nothing; it prints what comes next:

```sh
sh scripts/selfhost.sh --seed          # the seed embeds core/version.ei
BLESS=1 sh scripts/test-compiler.sh    # E0811's message names the MAJOR.MINOR: review the diff
```

then a section for the new version in each bumped repository's `CHANGELOG.md`, and a commit
in each.

A bump does the rest of the release prep itself (#205), in eider-lang and in every sibling
found:

- a sibling's own version: each `[package]` `version` that was its old `VERSION` in its
  eider.toml files, whether or not it has a `scripts/version.sh` (eider-profiler has none; the
  cli package of eider-rpc and of eider-openapi follow their repository);
- on a minor or major bump, the dependency pins: every `[deps.*]` table whose `git` is a
  sibling's repository (`eider-json`, `eider-http`, ...) gets that sibling's new `version`, in
  the siblings and the shopping example. A pin is a minimum version (eider-pkg), so a patch
  bump rewrites none;
- the series and version text: `eider = "<series>"` (also inside a quoted string of a test
  script), `this toolchain is <series>`, `port it to <series>`, `eider toolchain install
  <series>`, the `"toolchain"` of the `eiderc doc` goldens, the analyzer's session goldens
  (`serverInfo`), `eider add ... --version` lines for the libraries and the version/series
  output block of this page. Changelogs, `docs/decisions.md`, `docs/compiler.md`, the research
  and design notes and the seed are history and stay as they are.

It fails (exit 1, every place named) where it cannot finish: a sibling with no valid
`VERSION`, one whose own `version` line was not that `VERSION`, or text of the old series that
remains. `check` also fails while `vendor.lock` pins a release of another series. The commands
that need a commit come last, in the order to run them: the seed and the oracle, a commit per
repository, `git tag` and `git push` for the libraries and the shopping example (the
tools' tags are printed by `release.sh`), `scripts/vendor.sh` for eider-toml, eider-json and
eider-markdown at their new commits, and `eider-pkg update` in each directory with an
`eider.lock`, whose pins name the new tags. Prose that names a released version ("built with
the published toolchain 0.7.0") is not rewritten.

## Releasing

A release is published as a GitHub Release of klxdev/eider-lang, tagged `v<version>`. The
repository is public, so anyone can download a release, with no GitHub token
([eider](eider.md#installing-eider)). One command does
it:

```sh
sh scripts/publish.sh 0.1.0 --dry-run    # everything but the tag, the push and GitHub
sh scripts/publish.sh 0.1.0              # and then those
```

`scripts/publish.sh <version>`:

1. **Checks** that `<version>` is `VERSION`, the tree is clean, `CHANGELOG.md` has a
   `## <version>` section, the release key exists (mode 0600) and is the key embedded in
   `eider` and `install.sh`, and the tag doesn't exist yet.
2. **Runs `scripts/release.sh`** (below), which builds every file of the release into
   `target/release/assets/v<version>/` after the release tests are ALL GREEN.
3. **Signs** `SHA256SUMS` with the release key (`SHA256SUMS.minisig`), checks the signature,
   and installs the release from that directory into a scratch `EIDER_HOME` with the
   release's own `eider`, then builds and runs a program with it.
4. **Publishes** (not with `--dry-run`): tags `v<version>` (annotated) in eider-lang at
   HEAD, pushes the tag, and creates the release with `gh release create v<version>
   --verify-tag`, its notes taken from the CHANGELOG section, with every file of the assets
   directory.

The siblings (eider-analyzer, tree-sitter-eider, eider-profiler) keep their own versions:
`RELEASE.toml` records the commit of each, and `release.sh` prints the commands to tag
them too.

A release is built from a verify run in which no leg was skipped (a skipped leg hides what it
would have found). On a machine that cannot run a leg for good (a TSan that cannot follow
`longjmp` on glibc 2.4x, the other clang versions, a musl sysroot), the owner can release anyway
with `sh scripts/publish.sh <version> --allow-skipped-legs` (`release.sh` takes it too): the
release says so, in `skipped_legs` of RELEASE.toml and in the release notes, which list each skipped
leg. `--skip-verify` is different: it builds nothing that may be released.

A verify run that ended ALL GREEN is remembered (`scripts/verify-stamp.sh`, `target/verify-green.*`) for the exact state it
ran on: the eider-lang commit, the commit of each library repository next to it (a dirty or absent one is part of the
state) and the versions of cc, clang, gcc, wasm-ld, node and zig. `release.sh` reuses it instead of running verify again
when it matches, and the same goes for selfhost; a dirty eider-lang tree has no state, so nothing is recorded or reused.
Within a selfhost, the compiler tests are not run again when verify passed them for the same state and
settings on a compiler byte-identical to stage2.
When a record is not reused the scripts say why in one line (`sh scripts/verify-stamp.sh why verify`, `why selfhost`,
`why compiler <binary>`): what was compared and the first part that differs, for example
`not reused: clang differs: recorded ..., now ...`. A verify run ends with a `not run (N):` list of every check
it skipped and the reason.
The release's own build is always from scratch.

### What a test run repeats

Only what a change can affect. `scripts/green.sh` keeps a record for each unit that passed: a leg of
`verify.sh`, a library of `check-tools.sh`, a version of `clang-matrix.sh`, `selfhost.sh`, and the compiler's
own tests for a given compiler binary. The record's key is a hash of the unit's inputs:

- every file of the checkout, committed or not, except those the unit is known not to read (the list is
  `ignored` in `scripts/green.sh`; a file nobody listed counts as an input of every unit);
- the versions of the compilers, linkers, node, zig, Lean, CBMC and the C library, and the settings that change what is tested;
- for a library: its own checkout and those of the libraries it builds on.

A unit with a record for the same key is not run: its `ok` lines are printed again with a line
`reused <unit>: ...` that names the commit and time of the run, and `QUALIFICATION.txt` has those lines too.
So:

| Changed | What runs |
|---|---|
| prose (`docs/`, `CHANGELOG.md`) | the legs `docs` and `misc` |
| one library | that library, the libraries that build on it, and `misc` when `vendor.lock` changes |
| a test of std | the legs `std`, `compiler`, `driver`, `safety`, `sanfuzz` and `misc` (they read every `.ei` file), seed and selfhost, the full clang matrix |
| a C or shell file of `tests/core` or `tests/cbmc` | the legs `core` or `memsafe`, `docs` and `misc` |
| the compiler or std | everything but `memsafe` (proofs, CBMC) |
| the C core | everything |

Nothing is recorded for a unit that failed, skipped something, or whose files changed while it ran. What a run with
sanitizers passed also counts for a run without them, so the release tests don't repeat the
qualification's.

```sh
sh scripts/verify.sh                 # what the changes since the last green runs can affect
VERIFY_ALL=1 sh scripts/verify.sh    # everything, whatever is recorded
sh scripts/green.sh why std          # which inputs of a unit changed since it last passed
sh scripts/test-compiler.sh --only "run cache" --times     # some parts of the compiler's tests
```

The records are files in `target/green` (`$EIDER_GREEN_DIR` names another directory): copy it to a new
machine to keep them.

What does run, runs in parallel: the legs (`$VERIFY_JOBS`), and inside them the parts of `test-compiler.sh`
(`$TEST_JOBS`), the libraries of `check-tools.sh` (`$TOOLS_JOBS`), the run tests (`$RUN_JOBS`), and the C core's and CBMC's checks
(`$CORE_JOBS`, `$CBMC_JOBS`).

### Signing in GitHub

The release key is not on the machines that build releases (they are short-lived containers).
It is the secret `EIDER_RELEASE_KEY` of the GitHub environment `release` of klxdev/eider-lang
(decision C937), so a release is made in two halves:

```sh
sh scripts/ship.sh 0.9.0 --unsigned      # qualify, test, build, tag: a draft release without signatures
gh workflow run sign-release.yml --repo klxdev/eider-lang --ref main -f version=0.9.0
```

1. `--unsigned` (`ship.sh` and `publish.sh` take it) does every step above that needs no key and
   creates the release as a **draft**: the tag is pushed, the files are uploaded, nothing is signed
   and nobody without write access sees it.
2. The workflow **Sign release** (`.github/workflows/sign-release.yml`) is started by hand with the
   version. It runs in the environment `release`, which only the branch `main` may use and which
   waits for its reviewer: **approving the run is the decision to publish**. It checks out the tag
   and runs `scripts/sign-release.sh`, which
   - requires the tagged commit to be on `main`, and the release to be a draft;
   - downloads the draft's files and checks each against `SHA256SUMS`, with no file unlisted;
   - checks that the secret is the key of `packages/eider/release.pub`, signs `SHA256SUMS` (and
     `QUALIFICATION.txt`) with minisign in the legacy format, and verifies the signatures;
   - installs the signed release with the release's own `eider`, which checks the signature as a
     user's does, and runs a program;
   - uploads the signatures and publishes the release.
   With `dry_run` it stops before the upload. A failed run leaves the draft as it was.

The workflow uses no third-party action: git, gh and the runner distribution's minisign. Anyone who
can change the environment `release` or approve its runs can sign a release, so keep both with the
owner. `sh scripts/publish.sh <version>` without `--unsigned` still signs with a key file, for a
machine that holds one.

### Release tests and qualification

A release tests that Eider works; qualification checks that it is safe. They run apart.

| | Release (`release.sh`, `VERIFY_SCOPE=release`) | Qualification (`scripts/qualify.sh`) |
|---|---|---|
| compiler | compile-fail suite, oracle, determinism, LLVM, fmt, watch, cross, wasm, `tests/safety` | the oracle's sanitizer and leak passes, 1,000 sanitizer fuzz mutants, the `tests/safety` TSan run |
| programs | `gcc` and `clang` run tests, export | `asan` and `tsan` run tests |
| core, std | functional tests (and UBSan in trap mode) | ASan, UBSan, TSan |
| seed, self-hosting | seed current, `wasm2c` tests, fixed point | `wasm2c` and stage0 under sanitizers, seed fuzzing, leak check |
| libraries, tools | siblings, packages, pkg, docs, eider, crypto vectors | crypto vectors under ASan+UBSan |
| clang versions | the quick matrix (`llvms`) | the full matrix |
| proofs | | Lean proofs, CBMC |

`scripts/qualify.sh` writes `target/qualification/<commit>.txt`; only a record that says `result: qualified`
supports the memory-safety claim. `publish.sh` on its own does not wait for it: `RELEASE.toml` says
`qualification = "pending"` and the release notes make no claim.

### One command

```sh
sh scripts/ship.sh 0.9.0             # qualify (or reuse the record), then publish
sh scripts/ship.sh 0.9.0 --dry-run   # everything but the tag, the push and the GitHub release
sh scripts/ship.sh 0.9.0 --pending   # publish without qualification, as pending
```

`ship.sh` is the release in one step. It accepts a qualification record that says `qualified` for this very
commit, siblings and toolchain, and runs `qualify.sh` when there is none; a `failed` or `incomplete` result stops
it with the failing or skipped checks. It then runs `publish.sh`, which writes `qualification = "qualified"` to
`RELEASE.toml`, says so in the notes, and adds the record to the release as `QUALIFICATION.txt` with its own
signature (`QUALIFICATION.txt.minisig`, the release key). Each step prints what it runs or reuses and why.

A change to a rule, to the C core's buffer code or to the model still updates its proof, harness or corpus in the same
commit. A release's `CHANGELOG.md` section has a **Soundness** line when it fixes a violation of the claim
(`docs/design/soundness-policy.md`); an S0 or S1 fix is its first item.

### What scripts/release.sh builds

```sh
scripts/release.sh [--skip-verify] [--targets "linux-x86_64 linux-aarch64"] [--no-binaries]
```

1. **Checks.** eider-lang and the three siblings are present and clean (no uncommitted or
   untracked files; `EIDER_SIBLINGS` or `EIDER_ANALYZER`, `TREE_SITTER_EIDER`,
   `EIDER_PROFILER` find them, default next to the checkout); `scripts/version.sh check`
   and `check-siblings` pass; each `CHANGELOG.md` has a `## <version>` section; the seed's
   `eiderc --version` and `eider-pkg --version` print the version; `scripts/verify.sh`
   ends with ALL GREEN, its tools leg having built and tested the siblings;
   `scripts/selfhost.sh` prints SELF-HOSTED.
2. **The manifest.** `RELEASE.toml` lists each component's exact version, commit and tag,
   the targets and how they were built, and the release key's id:

   ```toml
   [release]
   version = "0.1.0"
   series = "0.1"
   date = "2026-10-31"
   verified = true
   backend = "c"
   clang_tested = ["17.0.6", "20.1.8", "22.1.8", "23.1.5"]
   release_key = "533A12EDFCBCE054"

   [component.eider-lang]
   version = "0.1.0"
   commit = "<40 hex digits>"
   tag = "v0.1.0"
   contains = ["eiderc", "core", "std", "eider-pkg", "eider-doc", "eider", "docs"]

   [component.eider-analyzer]
   version = "0.1.0"
   commit = "<40 hex digits>"
   tag = "v0.1.0"

   [target.linux-aarch64]
   archive = "eider-0.1.0-linux-aarch64.tar.gz"
   eider = "eider-0.1.0-linux-aarch64"
   built_with = "zig 0.13.0 cc -target aarch64-linux-musl (static)"
   tested = false   # cross-built; untested until an aarch64 machine or CI exists
   ```

3. **The source bundle.** `eider-<version>.tar.gz` holds RELEASE.toml, a README, and each
   repository's committed files at its commit, side by side: `eider-lang/` (the seed, core,
   std, the compiler, scripts, eider-pkg, eider-doc, eider, the packages and the docs; not
   the tests), `eider-analyzer/`, `tree-sitter-eider/` and `eider-profiler/`. The README
   says how to build all of it with only a C compiler, plus node for regenerating the
   grammar.
4. **The toolchains.** For each target, static executables built with `zig cc -target
   <arch>-linux-musl`: `eiderc` from the seed, `eider-pkg`, `eider-doc`, and `eider` (with
   the AWS-LC backend's portable build, for its signature checks). zig is used by this
   release tooling only, because it cross-compiles against musl out of the box (`mise use
   -g zig@0.13`, or `ZIG=<path>`); the language and the toolchain still need only a C
   compiler. `eider-<version>-<target>.tar.gz` holds `eider-<version>-<target>/` with
   `bin/{eiderc,eider-pkg,eider-doc,eider}`, `core/`, `std/`, `compiler/`, `packages/crypto/`
   and `lib/crypto/awslc-noasm/` (AWS-LC built for the target with the same zig, the backend a
   program that imports crypto links: decision C898), `VERSION`, `LICENSE`, `toolchain.toml` and a README; `eider-<version>-<target>` is `eider` alone, for `install.sh` and `eider
   self update`. Smoke tests: `file` and `readelf` check that every binary is a static
   executable for the target's machine, and on a machine of the target's architecture
   each `--version` is run and a program is built and run with the unpacked toolchain,
   through `eiderc` and through `eider`, and a project with `[deps.crypto] toolchain = true`
   is fetched, built and run with the unpacked toolchain alone (no `scripts/`, no AWS-LC
   sources); `readelf` checks the machine of the shipped `libeider_crypto.a` too. **linux-aarch64 is cross-built and untested**
   beyond `file` and `readelf` until an arm64 machine or CI exists (`tested = false`).
5. **The assets.** `target/release/assets/v<version>/` collects the two toolchain archives,
   the two `eider` binaries, the source bundle, `RELEASE.toml`, `install.sh` and
   `SHA256SUMS` (the SHA-256 of each). It is also a release directory `eider` can install
   from: `EIDER_RELEASES=file://$PWD/target/release/assets eider toolchain install`.

Every archive is reproducible: entries sorted, owner and group 0, modes normalized, every
mtime the eider-lang commit's time, `gzip -n`; the same commits give the same bytes.
`--skip-verify` leaves out the verify and selfhost runs to try the script (RELEASE.toml
then says `verified = false`, and publish.sh accepts it only with `--dry-run`), and
`--no-binaries` stops after the source bundle.

## Keys and verification

Releases are signed with one Ed25519 key in [minisign](https://jedisct1.github.io/minisign/)'s
format. Its public key is in eider-lang as `packages/eider/release.pub`, compiled into
`eider` (`packages/eider/release_key.ei`) and written into `install.sh`:

```text
untrusted comment: minisign public key 533A12EDFCBCE054
RWRU4Lz87RI6U3ezc4ZsUqzalMDhVAQTTCRVYOZngxw1s7sv4LFrSTG4
```

**The secret key** is the secret `EIDER_RELEASE_KEY` of the GitHub environment `release`
("Signing in GitHub" above), and never in a repository. GitHub does not give a secret back, and
no other copy of the current key was kept: if the secret is deleted, the key is replaced again.
On a machine that signs with a key file it is `~/.config/eider/release.key` (or
`$EIDER_RELEASE_KEY`), mode 0600 in a 0700 directory. The key is **unencrypted**: minisign's
key derivation is set to none (`minisign -G -W` writes the same format), so signing needs no
passphrase. A keypair is made with:

```sh
sh scripts/release-key.sh            # generate the keypair, embed the public key
sh scripts/release-key.sh --embed    # embed the existing key's public key again
sh scripts/release-key.sh --print    # print it
```

The key was replaced for 0.7.7 (the first one, `51439F1DFD014199`, signed releases up to 0.7.6; its secret
half was no longer anywhere: decision C914). An `eider` older than 0.7.7 rejects releases signed by the new key, so it
is reinstalled once with `install.sh` (`eider self update` cannot do it).

It was replaced again for 0.9.0 (`E679042E15631DD2` signed 0.7.7 to 0.8.2; its secret half was on a
development container that no longer exists: decision C937). The new key `533A12EDFCBCE054` was generated
on the release build machine with `eider-sign keygen`, stored as the environment secret and deleted
from the machine. An `eider` older than 0.9.0 rejects 0.9.0 and later, and the 0.9.0 `eider`
rejects 0.8.2 and earlier: reinstall once with the new `install.sh`.

`release-key.sh` refuses to overwrite a key. A new key means a new `eider` for everyone
(the old one rejects releases signed by another key), so replace it only if it is lost or
exposed, and say so in the CHANGELOG.

**What is signed.** `SHA256SUMS` is signed with the legacy `Ed` algorithm (Ed25519 over
the file itself; eider and install.sh refuse minisign's prehashed `ED`). The trusted
comment is

```text
timestamp:<unix time>	file:SHA256SUMS	release:eider <version>
```

(tab-separated), and the global signature covers it. eider, install.sh and minisign
check the same things: the signature's key id is the release key's, the signature over
`SHA256SUMS` and the global signature over the trusted comment are valid, the trusted
comment names the release being installed, and each download's SHA-256 is the one
`SHA256SUMS` lists. To check a release by hand:

```sh
minisign -Vm SHA256SUMS -P RWRU4Lz87RI6U3ezc4ZsUqzalMDhVAQTTCRVYOZngxw1s7sv4LFrSTG4
sha256sum -c SHA256SUMS
```

or with eider-lang's own tool, `target/eider-sign verify packages/eider/release.pub
SHA256SUMS` (built by `scripts/eider --build-only`; `eider-sign keygen | pubkey | sign |
verify | sha256`, packages/eider/signtool.ei).

## What every shipped tool provides

A tool in its own repository (eider-analyzer, tree-sitter-eider, eider-profiler, and any
future one) is part of a release when it has:

- **`VERSION`** at its root: `MAJOR.MINOR.PATCH`, with the toolchain's MAJOR.MINOR.
- **`--version`** printing `<tool> <VERSION>` on stdout, exit 0 (more after it is allowed,
  such as the toolchain it was built with: `eider-analyzer 0.1.0 (eider 0.1.0)`). An Eider
  tool keeps an Eider copy of VERSION (eider-analyzer's `lsp_version.ei`) and imports
  `core/version` for the toolchain's.
- **`eider = "<MAJOR.MINOR>"`** (or a range that accepts it) in its eider.toml, if it is written in Eider.
- **A build check**: its build script reads the toolchain checkout's `VERSION` and stops,
  with a message naming both versions, when the MAJOR.MINOR differs or there is none.
- **`scripts/version.sh check` and `sync`** (optional, recommended): `check` exits 1 when a
  file that repeats the version (package.json, a plugin manifest, the Eider constant)
  disagrees with `VERSION`; `sync` writes `VERSION` into them. eider-lang's `version.sh`
  calls them.
- **`CHANGELOG.md`** with a `## <version>` section per release.

### eider-profiler

eider-profiler is built in its own repository and must have: `VERSION` (`0.1.0`);
`eider-profiler --version` printing `eider-profiler 0.1.0`; `eider = "0.1"` in its
eider.toml; `scripts/build.sh` refusing an eider-lang checkout whose `VERSION` has another
MAJOR.MINOR (or none) with a clear message and a nonzero exit; `CHANGELOG.md` with a
`## 0.1.0` section; and preferably `scripts/version.sh check|sync` as above. Until then
check-siblings checks only its `VERSION`.

### eider-doc

eider-doc lives in eider-lang (`packages/doc`) and has the toolchain's version, not one of
its own: `packages/doc/eider.toml` says `version = "<VERSION>"` and `eider = "<MAJOR.MINOR>"`
(`scripts/version.sh check` holds both, and `bump` rewrites them), and `eider-doc
--version` prints `eider-doc <VERSION>` with `VERSION` from `core/version`, as eiderc and
eider-pkg do:

```eider,ignore
import core.sys
import core.version
import std.bytes
import std.io

// in the argument loop, before the commands
if is(a, "--version") {
    let mut l = sys.lit("eider-doc ")
    bytes.append(inout l, sys.lit(version.VERSION))
    io.outln(l)                                // eider-doc 0.1.0
    env.exit(0)
}
```

(`eider,ignore`: a fragment of eider-doc's `main`.)
