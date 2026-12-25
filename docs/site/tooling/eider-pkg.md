# The package manager: eider-pkg

`eider-pkg` creates packages, edits their dependencies, resolves the dependency graph,
checks every dependency's capabilities against its grant, and writes `eider.lock`. It is
written in Eider (`packages/pkg`). In a checkout, run it as `scripts/eider-pkg`, which
builds `target/eider-pkg` when its sources change and sets `EIDER_ROOT` to the checkout.
eider-pkg reads TOML with eider-toml, a release the checkout pins in `vendor.lock`: the first
run fetches it into `.vendor/toml` and checks its content hash, from a checkout of eider-toml
next to eider-lang (`../eider-toml`, or `EIDER_SIBLINGS`/`EIDER_TOML`), a local mirror or
tarball (`EIDER_VENDOR_SOURCES`), or GitHub; with none of them it stops with exit 3 and says
what it tried (the repository's `LAYERS.md`, "Vendored libraries").

The compiler doesn't need eider-pkg to build: it reads `eider.toml` and `eider.lock`
itself and finds each dependency's directory from the lock. eider-pkg is what writes the
lock and fetches git packages.

## Commands

```text
eider-pkg [-C dir] init [name]
eider-pkg [-C dir] add <name> --path <dir> [--uses a,b | --confirm | --no-grant]
eider-pkg [-C dir] add <name> --git <url> (--version <v> | --rev <r>) [--uses a,b | --confirm | --no-grant]
eider-pkg [-C dir] remove <name>
eider-pkg [-C dir] grant <name> <cap,...>
eider-pkg [-C dir] revoke <name> <cap,...>
eider-pkg [-C dir] fetch [--offline] [--grant a,b | --grant-all]
eider-pkg [-C dir] update [--offline] [--grant a,b | --grant-all]
eider-pkg [-C dir] vendor
eider-pkg [-C dir] tree
eider-pkg [-C dir] audit [--db <dir>] [--json]
eider-pkg [-C dir] vet
eider-pkg [-C dir] vet certify <package> --who <text> [--criteria <text>] [--notes <text>]
eider-pkg hash <dir>
eider-pkg --version
eider-pkg --help
```

`-C dir` runs the command in `dir` (default: the working directory); paths in other
arguments are relative to it.

| Command | What it does |
|---|---|
| `init [name] [--template cli\|lib\|service\|wasm]` | Write `eider.toml` (name from the argument or the directory, version `0.1.0`, `main = "main.ei"` or the library's `entry`, `eider` the toolchain's MAJOR.MINOR) and the template's files that do not exist yet ([Templates](#templates); default `cli`: a `main.ei` that prints a line, with a test). Refuses if `eider.toml` exists. |
| `add <name> (--path P \| --git URL ... \| --toolchain)` | Append a `[deps.<name>]` table, resolve, grant the package what it uses (`uses = [...]`, sorted; see [Grants](#grants)), check grants and write `eider.lock`, printing `added <name> <version> — it uses: <caps> (granted)`. If resolution or a grant check fails, `eider.toml` is restored. `--confirm` asks first (y/N, on standard input); `--no-grant` writes no grant, and when the package uses something keeps the table but stops before writing `eider.lock`; `--uses io,fs` is an explicit grant, which must cover what the package uses. |
| `remove <name>` | Delete the `[deps.<name>]` table (an inline `name = { ... }` entry must be removed by hand) and re-resolve. |
| `grant <name> <cap,...>` | Add capabilities to the `uses` of `[deps.<name>]`, in place (E0204's help names this). No resolving: the next build sees it; `eider.lock`'s copy of the grants follows at the next `fetch`. |
| `revoke <name> <cap,...>` | Take capabilities out of it, the same way. A package that still uses one fails to build (E0204), and `fetch` stops on it, until it is granted again. |
| `fetch` | Resolve, keeping the commits `eider.lock` pins, fetch what is missing into the store, hold every direct dependency's grant to what it uses (narrow one that shrank, stop on one that grew unless `--grant <name>,...` or `--grant-all` accepts it), check grants and write `eider.lock`. |
| `update` | The same, ignoring the pins: re-resolve every git dependency from its tags and refresh the mirrors (tags can move). |
| `vendor` | Copy every git package into `.vendor/<name>`, drop vendored packages the graph no longer has, and check that resolving from `.vendor/` alone gives the same lock. The compiler then reads `.vendor/` before the store, so the project builds offline with no store. `.vendor/` is hidden; commit it or ignore it, as you choose. |
| `tree` | Print the locked graph, each package with its version and grants; a package seen before is marked `(*)`. |
| `audit [--db <dir>] [--json]` | Match the packages of `eider.lock` against a local directory of advisories and say which ones the program can reach ([Advisories](#advisories-audit)). Exit 1 when one is reachable. |
| `vet` | Check that every locked dependency has an audit record for its version, hash and grant in `supply-chain/audits.toml` ([Audit records](#audit-records-vet)). Exit 1 when one has none. |
| `vet certify <package> --who <text>` | Append an audit record for the locked version of a package. |
| `hash <dir>` | Print the content hash of a directory, as the lock records it. |
| `--version` | Print `eider-pkg <version>`: the toolchain's version (VERSION; see [Releases](releases.md)). Only before a command: `add --version` is a dependency's version. |
| `--help` | Print the commands. |

`--offline` makes `fetch` and `update` fail instead of touching the network. Only `add`,
`remove`, `fetch`, `update` and `vendor` ever do, and `fetch` only when a pinned commit
isn't already in the local mirror. Errors are printed as `eider-pkg: <message>` with exit
code 1 on stderr (one line, except the capability diff below); stdout carries only what a
command reports when it succeeds, notes included. `audit` and `vet` use the exit code as
their answer: 0 clean, 1 a finding (printed on stdout), 2 an error.

## Templates

`eider-pkg init --template <name>` (and `eider new <name> --template <name>`) starts the kind of project
you want. Each writes `eider.toml` with `eider = "<the toolchain's MAJOR.MINOR>"` and the files below, none over
an existing file, and every one has a test that passes:

| Template | Files | What it is |
|---|---|---|
| `cli` (default) | `main.ei` | a program with a `main` that prints a line, and a test |
| `lib` | `<name>.ei` | a library: `entry = "<name>.ei"` and no `main`, a `pub fn` and its test; importers write `import <name>` |
| `service` | `main.ei` | an HTTP service on [eider-http](https://github.com/klxdev/eider-http): `[deps.http]` at the toolchain's MAJOR.MINOR.0 granted `clock`, `fs`, `io`, `net` and `threads`, a router with one route, `main` serving on 127.0.0.1:8080 and a test through `http/testing`; `eider-pkg fetch` (or the first build) fetches the dependency |
| `wasm` | `<name>.ei` | a WebAssembly module: `export fn add`, built with `eider build --wasm <name>.ei -o <name>` |

```sh
eider new api --template service
cd api && eider test main.ei
```

## Grants

A dependency may use only the capabilities its depender grants it (`uses = [...]` in
`[deps.<name>]`; [Capabilities](../guide/capabilities.md)). The grant is the recorded
consent, and eider-pkg writes it from what the compiler says the package uses
(`eiderc caps` over every module of the package):

```text
$ eider-pkg add http --git https://github.com/klxdev/eider-http.git --version 0.10.0
added http 0.8.1 — it uses: clock, fs, io, net, threads (granted)
locked 3 package(s)

$ eider-pkg update
eider-pkg: more capabilities than granted (eider.lock is not written):
  http 0.8.1 now also uses: fs (granted: clock, fs, io, net, threads)
    first used: fs (static.ei:12)
to accept: eider update --grant http (or --grant-all)

$ eider-pkg update --grant http
locked 3 package(s)

$ eider-pkg fetch
note: http 0.8.2 no longer uses: clock; its grant is narrowed to: fs, io, net, threads
locked 3 package(s)

$ eider-pkg grant json io
json: uses = ["io"] (granted io)
```

- **Only direct dependencies.** `fetch` and `update` compute each direct dependency's set
  and compare it with the grant. Growth stops the command before `eider.toml` or
  `eider.lock` is written, with every grown package in the diff; shrinking narrows the grant
  and prints a note. A dependency's own dependencies are granted by its own `eider.toml`
  (written the same way by its author), and held to the intersection of what their dependers
  grant: the error then names every missing capability and the `uses = [...]` that covers
  them.
- **Edits keep the file.** Only the `uses` of one `[deps.<name>]` table is rewritten (a
  multi-line array becomes one line; the indentation and a comment after it are kept), or a
  `uses` line is added after the table's last key. Comments, blank lines and other tables
  are left byte for byte.
- **Policy.** An optional `[policy]` bounds what this manifest may grant:

  ```toml
  [policy]
  deny = ["ffi"]            # never granted to any dependency

  [policy.allow]
  net = ["http", "rpc"]     # only these dependencies may be granted `net`
  ```

  An automatic grant, an accepted growth, `--uses`, `grant`, or a hand-written grant found by
  `fetch` that breaks it fails with the rule: ``cannot grant `ffi` to `cffi`: the policy
  denies it to every dependency ([policy] deny = ["ffi"] in <dir>/eider.toml)``.

## eider.toml

```toml
[package]
name = "warehouse"          # lowercase letters, digits and `_`, starting with a letter; not `core` or `std`
version = "0.1.0"           # MAJOR.MINOR.PATCH
entry = "warehouse.ei"      # what `import warehouse` loads (default: <name>.ei)
main = "main.ei"            # the program, for packages that are one (optional)
eider = "0.10"               # the toolchain it needs (optional; the compiler checks it, E0811): "0.10", ">=0.10" or ">=0.10, <0.12" (a floor may name a patch: ">=0.10.3")
description = "What it is"  # optional
sandbox = true              # optional: build its programs sandboxed (see Capabilities, the runtime sandbox)

[deps.json]                 # one table per dependency; the key is the package's own name
git = "https://example.com/json.git"
version = "1.2.0"           # a minimum version: the tag v1.2.0 (or 1.2.0)
uses = ["io"]               # the capabilities granted to it (default: none); `add` writes it

[deps.geom]
path = "../geom"            # a local directory

[deps.edge]
git = "https://example.com/edge.git"
rev = "main"                # a branch, tag or commit instead of a version

[deps.crypto]
toolchain = true            # a package the toolchain ships (only `crypto`), versioned with it
uses = ["io"]

[policy]                    # optional: what this package may grant (see Grants)
deny = ["ffi"]
[policy.allow]
net = ["json"]

[lints]                     # optional: lint levels for `eiderc lint` ("allow", "warn" or "deny")
unused_uses = "deny"

[build]                     # optional: how `eiderc build` builds the package's programs
target = "x86_64-linux-musl" # the default `--target`: a static executable (see Cross-compiling)

[ffi]                       # optional: the unmanaged code the package contains (E0814)
symbols = ["deflate"]       # the C symbols its `extern "c"` functions may bind
libs = ["z"]                # the C libraries it links (-lz)
```

eider-pkg reads the file with eider-toml's document parser into typed records, as it reads
`eider.lock`: an error names the line of the value it is about (`eider.toml:4:1: unknown key
`package.verison``), the first in the order of the file, and what is not valid TOML is
refused with its line and column (`eider.toml:6:1: the table is defined twice`). The compiler
reads the same file with its own smaller reader (it depends only on `core` and `std`), so a
manifest stays in the TOML that reader takes, which is what eider-pkg writes and this page
shows: basic strings (`"..."`), booleans, integers, arrays of strings, inline tables, dotted
keys. eider-pkg refuses the rest (a literal `'...'` or multi-line string, a float, a date)
rather than accept a manifest the compiler cannot read.

Unknown keys are errors (a typo like `verison` is caught). `[ffi]` takes `symbols` (C identifiers) and `libs`
(library names), both arrays of strings; the compiler holds the package's externs to `symbols` (E0814) and links
`libs` whenever the package is in a build ([the unsafe contract](../reference/unsafe-contract.md#the-ffi-table)). A dependency needs exactly one of
`path`, `git` and `toolchain = true`; a git dependency exactly one of `version` and `rev`; a
path or toolchain dependency neither.

`toolchain = true` names a package the toolchain itself ships under its `packages/` (today
`crypto`, with the AWS-LC backend that a program importing it links; `add crypto --toolchain`
writes the table). It is not fetched and has no version of its own to ask for: it is the
running toolchain's, and `eider = "MAJOR.MINOR"` in `[package]` says which toolchain that
is. Unlike a path dependency a git package may have one, so a library on crypto (eider-tls,
eider-postgres, eider-sql) is consumable through git by a user with only an installed
toolchain. Grants (`uses`) apply to it as to any dependency, and two packages in a graph can
not mean different things by `crypto` (a path or git `crypto` next to the toolchain's is an
error). Other names are refused; the toolchain's `core` and `std` need no declaration. `uses` takes `io`, `fs`, `net`, `clock`, `threads` and `ffi`. `eider` must be a
MAJOR.MINOR (`"0.1"`, not `"0.1.0"`: exactly that series), a floor (`">=0.1"`: that series
or any later one) or a floor and a ceiling (`">=0.1, <0.3"`, the ceiling excluded). A floor
may name a patch (`">=0.10.3"`, `">=0.10.3, <0.12"`: version 0.10.3 or later), for a package
that needs what a patch release added; nothing else may (`"0.10.3"` and `"<0.12.1"` are
errors). eider-pkg checks the form, in the project's manifest and in every dependency's,
and the compiler checks it against the toolchain on every build. `init` writes the plain
form. The eider-pkg and compiler of 0.10.2 and older do not know a floor with a patch and
refuse it as a value that is not one of the forms (the compiler with E0811), at the
manifest's line.

A package's modules import their own modules by the package's name (`import warehouse.util`),
and the toolchain and their direct dependencies by theirs: `import json` loads the entry
module, `import json.a.b` the file `a/b.ei`. Importing a package that isn't a direct
dependency is E0809.

## eider.lock

Written by eider-pkg; commit it, and don't edit it:

```toml
# eider.lock: written by `eider-pkg`. Do not edit.
version = 1

[[package]]
name = "geom"
version = "0.2.0"
source = "path+../geom"
deps = []
grants = []

[[package]]
name = "json"
version = "1.2.0"
source = "git+https://example.com/json.git#<commit>"
hash = "sha256-<hex>"
deps = []
grants = []
```

Every package in the graph is listed once: its version, where it comes from (a path, or a
git URL and the exact commit, or `toolchain+packages/crypto`: a directory below the running
toolchain's root), for git packages the SHA-256 content hash of its files, the
names of its dependencies, and the capabilities it was granted. A package whose directory,
lock entry or files are missing when the compiler needs it is E0810, with the fix
`run eider-pkg fetch in <dir>`. eider-pkg reads the file as typed records: a key it does not
know is ignored, a key of the wrong type is an error that names it
(`eider.lock:1:1: package[0].deps: expected a list, found a string`).

## Resolution

- **Minimal version selection**, as in Go: every requirement reachable from the root is
  visited, and for each package the highest *required* version wins (not the newest
  available). A version changes only when some requirement in the graph asks for a
  higher minimum, never because a newer release appeared.
- A version `1.2.0` is the tag `v1.2.0` (or `1.2.0`) in the repository, whose
  `eider.toml` must say `version = "1.2.0"`.
- A git package may only depend on other git packages (a path in a published package
  would mean nothing elsewhere).
- **Grants are the intersection** of what every depender grants a package, and after
  resolving, eider-pkg asks the compiler what each package really uses (`eiderc caps` on a
  probe package in `$EIDER_HOME/tmp` whose program imports its modules by name, located
  through an eider.lock like any program's: every module for a direct dependency, what the
  entry module reaches for the others, since which modules a library loads is its own
  business; eider-pkg reads no source text itself) and
  refuses the graph if a package uses more than its grant, naming everything missing:

```text
eider-pkg: package `notes` uses fs (notes.ei:4), io (log.ei:2) but is only granted []; its dependers must grant it `uses = ["fs", "io"]` in their [deps.notes] table
```

The compiler checks the same thing on every build (E0204). See
[Capabilities](../guide/capabilities.md).

## The store

Git packages live in a shared, immutable store, `$EIDER_HOME` (default `~/.eider`):

```text
~/.eider/
  git/<url-as-name>/        a bare mirror of each git source (the only network use)
  pkg/<name>-<hash16>/      an exported commit; immutable; re-hashed when used
  index/<commit>            the content hash of that commit's export
  caps/<key>                what a package uses, as the compiler said (below)
  tmp/                      staging
  lock/<url-as-name>        locked while the mirror of that name is cloned or updated
```

Several `eider-pkg` runs may use one store at the same time (parallel builds of one user, CI jobs that share a
home): each works in a staging directory of its own and renames what it finished into place. What a run that was
killed left in `tmp/` is removed by a later fetch, after a day.

A store directory whose files no longer match their hash is an error, never silently
used. The compiler finds a git package in `.vendor/<name>` next to the lock when that
exists, else in `pkg/<name>-<first 16 hex digits of its hash>`.

Every fetch hashes every file of every git package it uses. What a package *uses* (the
compiler's answer behind [Grants](#grants)) is kept in `caps/`, under a hash of the compiler,
the package's files and those of the packages it depends on, so a fetch that changes nothing
doesn't ask again. A kept answer can only confirm the grants already in `eider.toml`: when a
grant would change or a check fails, and for `add`, the compiler is asked again, and every
build holds the imports to their grants from the sources. Nothing is kept for a package that
depends on a path package, or when `EIDERC` is a script. `caps/` can be deleted at any time;
answers for old versions are not removed by themselves (each is under 1 KB).

## Environment

| Variable | Meaning |
|---|---|
| `EIDER_ROOT` | the toolchain checkout (with `core/` and `std/`); `scripts/eider-pkg` sets it |
| `EIDERC` | the compiler eider-pkg asks about capabilities, and `audit` about reachable functions (default `$EIDER_ROOT/target/eiderc`) |
| `EIDER_HOME` | the store (default `~/.eider`) |
| `EIDER_ADVISORIES` | the advisory database `audit` reads when `--db` is not given (default `$EIDER_HOME/advisories`) |
| `EIDER_PKG_OVERRIDE` | local checkouts standing in for git dependencies (below) |
| `EIDER_SIBLINGS`, `EIDER_TOML` | where `scripts/eider-pkg` finds eider-toml's checkout to fetch `.vendor/toml` from (default `..`) |
| `EIDER_VENDOR_SOURCES`, `EIDER_VENDOR_OFFLINE` | a directory of mirrors and tarballs for that fetch, and `1` to keep it off the network |

`git` must be on the `PATH` for git dependencies.

## Private git dependencies

For a `https://github.com/` URL, eider-pkg authenticates git with a token when one is at
hand: `GH_TOKEN`, else `GITHUB_TOKEN`, else what `gh auth token` prints (the same order
`eider` uses for releases). It runs git with `-c credential.https://github.com.helper=` (which
drops any other helper for github.com, a broken one included) and a one-off helper that
answers `x-access-token` and the token, read by the helper itself from the environment or
`gh`. The token is never on a command line, and `git -c` writes nothing to your git config or
to the store's mirrors. With no token, git uses your own credential setup. Other hosts always
use your git setup (a credential helper, or an SSH URL).

## Overriding a git dependency

`EIDER_PKG_OVERRIDE` names local directories that stand in for git dependencies, for
working offline or on a checkout of a dependency with changes of your own:

```sh
EIDER_PKG_OVERRIDE=json=../eider-json,http=/src/eider-http eider-pkg fetch
```

Each entry is `<name>=<dir>` (separated by commas or spaces; a relative directory is relative
to the current directory). A git dependency with that name, anywhere in the graph, is taken
from the directory instead of its repository: no network, no tag needed, and uncommitted
edits count. The files are the ones git would commit (`git ls-files --cached --others
--exclude-standard`, so `target/` and other ignored files stay out) when git knows the
directory's `eider.toml`, else every file but `.git`, `deps`, `.vendor` and `target`. They are
copied into the store under their content hash, where the compiler finds them through
`eider.lock` as for any git package, so the lock keeps the git source: with a checkout of
exactly the locked release, the lock is the one a fetch from the network writes (the same
commit and hash). Otherwise the lock records the checkout's `HEAD` and the new hash; fetch
again without the override before committing it. The checkout's `version` must be at least
the one required.

The library repositories' `scripts/build.sh` set it for the sibling checkouts next to them
(eider-lang's `scripts/check-tools.sh` builds them that way, with json from the toolchain's
pinned copy in `.vendor/json` when there is no eider-json checkout; `scripts/vendor.sh`).

## Advisories: `audit`

`eider-pkg audit` answers one question: does a known vulnerability affect this program?
It reads advisories from a directory on this machine and compares them with the packages
and versions in `eider.lock`. It downloads nothing.

The database is a directory of advisories in the [OSV format](https://ossf.github.io/osv-schema/),
one advisory per `.json` file, in any subdirectories. `audit` looks for it in this order:
`--db <dir>`, then `$EIDER_ADVISORIES`, then `$EIDER_HOME/advisories`. If the directory is
not there, the command says so and exits 2. How the files get there is up to you: a git
checkout of a shared advisory repository works.

An advisory:

```json
{
  "schema_version": "1.6.0",
  "id": "EIDER-2026-0001",
  "modified": "2026-11-02T10:00:00Z",
  "summary": "json.parse overflows the stack on deeply nested arrays",
  "affected": [
    {
      "package": { "ecosystem": "Eider", "name": "json" },
      "ranges": [
        { "type": "SEMVER", "events": [{ "introduced": "0" }, { "fixed": "1.2.4" }] }
      ],
      "ecosystem_specific": { "functions": ["json.parse"] }
    }
  ]
}
```

What `audit` reads of it:

| Field | Use |
|---|---|
| `id`, `summary` | printed |
| `withdrawn` | an advisory with this field is skipped |
| `affected[].package` | only entries with `"ecosystem": "Eider"` count; `name` is the package name in `eider.lock` |
| `affected[].ranges` | ranges of type `SEMVER`. Their `events` are read in version order: `introduced` starts a range (`"0"` is the first version), `fixed` ends it before that version, `last_affected` ends it after that version |
| `affected[].versions` | a list of exact versions; a locked version in it matches |
| `affected[].ecosystem_specific.functions` | the affected functions (below) |

A package in `eider.lock` matches when its name is the entry's and its version is in the
`versions` list or inside a range.

**Reachability.** A match does not mean the program runs the faulty code. When the entry
lists `functions`, `audit` asks the compiler which functions the program can reach from
`main` (`eiderc reach` on the package's `main`, or its entry module when it has no
`main`), and reports the advisory as:

- `reachable`, when the program can reach one of the listed functions, or when the entry
  lists no functions;
- `present, not reachable`, when the package is locked at an affected version but the
  program reaches none of the listed functions. It is printed, and it does not fail the
  command.

A function is written as the package, the module's path inside the package, and the
function: `json.parse` is `parse` in `json.ei` of the package `json`, `http.server.listen`
is `listen` in `server.ei` of the package `http`, and a method is `http.Request.header`.

The compiler's answer errs on the side of reachable. A function counts as reached when
some reached function calls it, stores it as a value or captures it in a closure, even if
that code never runs. If the compiler cannot answer (the package has no program, it does
not compile, or `$EIDERC` has no `reach` command), `audit` prints a note on stderr and
counts every match as reachable.

```text
$ eider-pkg audit --db ../advisories
EIDER-2026-0001 json 1.2.0: reachable
  summary: json.parse overflows the stack on deeply nested arrays
  fixed in: 1.2.4
  the program reaches: json.parse
EIDER-2026-0002 http 0.3.1: present, not reachable
  summary: http.server.listen accepts a request line of any length
  fixed in: no fixed version listed
  the program does not reach: http.server.listen
audited 2 package(s) against 14 advisories: 1 reachable, 1 present but not reachable
```

`--json` prints one object per match and no summary line:

```json
{"id":"EIDER-2026-0001","package":"json","version":"1.2.0","summary":"json.parse overflows the stack on deeply nested arrays","fixed":"1.2.4","reachable":true,"functions":["json.parse"],"reached":["json.parse"]}
```

`fixed` is the lowest fixed version above the locked one, or `null`. `functions` are the
ones the advisory lists, `reached` those of them the program reaches.

| Exit code | Meaning |
|---|---|
| 0 | no reachable advisory (matches that are not reachable may be listed) |
| 1 | at least one reachable advisory |
| 2 | no database, no `eider.lock`, a `.json` file that is not an advisory, or a usage error |

Limits: versions are `MAJOR.MINOR.PATCH`; a locked version of another form matches through
the `versions` list only. The root package itself is not checked, only what it depends on.

## Audit records: `vet`

`eider-pkg vet` answers a different question: has somebody we trust read this code? Each
project keeps its audit records in `supply-chain/audits.toml`, and `vet` checks that every
package in `eider.lock` has one. The root package is not checked.

```toml
# supply-chain/audits.toml

[[audits.json]]
version = "1.2.0"
hash = "sha256-3268192428e34354d44c46385cbf78e8c79cc9652b19f041b06756bc66326234"
criteria = "safe-to-deploy"
uses = []
who = "Ada <ada@example.com>"

[[audits.http]]
version = "0.3.1"
hash = "sha256-5edcc5e7d879df02a3c2e7335b9a9337875c7463f139855aacebd0c36a93071a"
criteria = "safe-to-run"
uses = ["io", "net"]
who = "Ada <ada@example.com>"
notes = "read server.ei and the header parser"

[imports.acme]
path = "../../acme-audits/audits.toml"
```

| Key | Meaning |
|---|---|
| `version` | the audited version |
| `hash` | the content hash of that version: the `hash` of `eider.lock` for a git package; for a path or toolchain package, which has none in the lock, the hash of its directory (`eider-pkg hash <dir>`) |
| `criteria` | free text that says what the audit claims, for example `safe-to-run` or `safe-to-deploy`. `vet` does not interpret it |
| `uses` | the capabilities the package was granted when it was audited |
| `who` | who audited it |
| `notes` | optional |

A locked package is vetted when a record has its name, its version and its hash, and
every capability the package is granted now is in the record's `uses`. The grant is the
`uses` of `[deps.<name>]` in `eider.toml` for a direct dependency, and the `grants` in
`eider.lock` for a dependency's dependency. So an audit stops counting when the code
changes (the hash), and when the package is allowed to do more than the auditor saw (the
grant). A grant that shrank still counts.

`vet` prints one line per package that is not vetted, with the reason, then a summary:

```text
$ eider-pkg vet
unvetted: http 0.3.1: granted capability fs was not part of the audit, which covers: io, net
unvetted: toml 0.8.1: no audit record
vetted 1 of 3 package(s); 2 unvetted (after an audit: eider-pkg vet certify <package> --who <name>)
```

The reasons are `no audit record`, `other version audited: <versions>`, `hash differs
from the audited one` and `granted capability <cap> was not part of the audit`. The exit
code is 0 when every package is vetted, 1 when one is not, 2 on an error (a file that does
not parse, a record without `version`, `hash` or `who`, a usage error).

**Recording an audit.** After reading a package:

```text
$ eider-pkg vet certify http --who "Ada <ada@example.com>" --criteria safe-to-run --notes "read server.ei"
certified http 0.3.1 (safe-to-run; uses: io, net) in supply-chain/audits.toml
```

This appends a record with the locked version, its hash and the package's grant now. It
creates the file if needed and leaves the rest of it as it was. `--criteria` defaults to
`safe-to-deploy`. Commit `supply-chain/audits.toml` with the project.

**Imports.** `[imports.<name>] path = "<file>"` names another `audits.toml`, for example
the one of another project of the same team. The path is relative to the directory of the
file that names it. Imported records count like the project's own, and the output says
where a record came from:

```text
vetted 3 package(s) (1 by this project's audits, 2 by import acme)
```

Imports inside an imported file are not read. An import is a file on this machine: an
import by URL is not provided yet, so share audit files through a checkout or a copy.

## Not yet

A package registry with a public checksum log, fetching an advisory database or audit
records over the network, and semver checks of a package's API (`api-diff`) are planned
(repository `docs/design/roadmap.md`, P1.8). The registry is designed and not built:
[Package registry and checksum log](../../design/registry.md) (the index, the checksum
log, the proxy, yanking and publishing from CI).
