# Package registry and checksum log (#10, #33)

Status: design. Nothing in this note is built. #10 asks for the design, #33 for the
services. Research behind it: `docs/research/dx-ecosystem.md`, section 6 (#97).

## What exists

eider-pkg (docs/site/tooling/eider-pkg.md) already has the parts a registry builds on:

- A package is a git repository named by its URL. A version `1.2.0` is the tag `v1.2.0`
  (or `1.2.0`), whose `eider.toml` says `version = "1.2.0"`.
- Resolution is minimal version selection (`packages/pkg/resolve.ei`). One version of a
  package per graph.
- `eider.lock` pins every git package to a commit and a content hash. The hash is the
  *tree hash*: SHA-256 over one line per file, `path NUL hex(sha256(content)) LF`, in byte
  order of the paths, without `.git`, `deps` and `.vendor` (`packages/pkg/store.ei`
  `tree_hash`, `eider-pkg hash <dir>`).
- The store (`$EIDER_HOME`) holds a mirror per source and one immutable export per commit,
  re-hashed when used. `vendor` copies the exports into the project.
- Capability grants: the compiler reports what each package uses (`eiderc caps`), and a
  package that uses more than it was granted does not resolve or build (E0204).
- `audit` matches the lock against advisories in OSV form and reports the ones the program
  reaches. `vet` checks audit records.
- No install-time code. Comptime has no capabilities.

## What is missing

1. **The first fetch is trusted.** The hash in `eider.lock` protects a project after its
   first `add`. Nothing says that the tree one user got for `json 1.2.0` is the tree
   everybody else got. A host, or whoever controls a repository, can move a tag or serve
   different content to different users.
2. **A source can disappear.** A deleted or renamed repository breaks every build that has
   no store or `.vendor/` copy.
3. **Nothing lists packages.** There is no place to ask what exists, which versions a
   package has, which of them should no longer be picked, and which toolchain each needs.
4. **Publishing has no identity.** Whoever can push a tag publishes. There is no record of
   which workflow of which repository made a version.

## Decisions

| | Decision |
|---|---|
| Identity | A package is its source URL. The registry adds no namespace of its own. |
| Order | The checksum log first, then the index and trusted publishing, then the proxy. |
| Integrity | A public, append-only log of `(source, version) -> tree hash`, in the Go sumdb model. |
| Resolution | Minimal version selection, unchanged. The registry never picks a version. |
| Yanking | A flag in the index. It stops new use and warns on existing use. It never changes a resolved graph. |
| Publishing | Short-lived OIDC tokens from CI. No passwords, no API keys. |
| Offline | A project with an `eider.lock` and a filled store or `.vendor/` builds with no service. |

The registry is three services with one configuration file. Each is useful without the
next.

```text
sum.eider.dev      the checksum log          what the bytes of a version are
index.eider.dev    the index                 which versions exist, and what they need
proxy.eider.dev    the proxy                 the bytes, kept after the source is gone
```

`https://index.eider.dev/config.json`:

```json
{"index": 1, "log": "https://sum.eider.dev", "proxy": "https://proxy.eider.dev",
 "log_key": "sum.eider.dev+<key id>+<base64 Ed25519 public key>"}
```

The log's public key is also compiled into eider-pkg, as the release key is compiled into
`eider` (`packages/eider/release_key.ei`). The copy in `config.json` is for tools; eider-pkg
trusts only its own.

## Names

A package's identity is its canonical source: the URL without scheme, credentials and the
`.git` suffix, lowercase host: `github.com/klxdev/eider-json`. The package name in
`eider.toml` (`json`) stays what importers write and stays a key local to a manifest
(`[deps.json]`).

Reasons: nobody can squat a URL they do not control; a private package needs no account
anywhere; every package that works today is already named this way.

The index can still answer `eider add json`: it lists the sources whose package name is
`json`, the user picks one, and eider-pkg writes the `git` URL into `eider.toml` as today.
A short name is never stored in a manifest or a lock.

## Index

Static files over HTTPS, one per package, at the package's canonical source:

```text
https://index.eider.dev/github.com/klxdev/eider-json
```

One JSON object per line, one line per version, oldest first:

```json
{"v":1,"name":"json","source":"https://github.com/klxdev/eider-json.git","version":"0.10.0","commit":"177f5b2135ce8df306d56ae2230a158bc89bb4cd","hash":"sha256-c5b0f23061f3015d32055acbfd4065f1db605e1afee09886e6560f1fb0f428e0","manifest":"sha256-<hex>","eider":">=0.10","deps":[{"name":"toml","source":"https://github.com/klxdev/eider-toml.git","version":"0.10.0"}],"uses":[],"yanked":null,"published":"2026-11-02T10:00:00Z","by":{"issuer":"https://token.actions.githubusercontent.com","repository_id":"901","workflow":".github/workflows/release.yml"}}
```

| Field | Meaning |
|---|---|
| `v` | the line format, `1` |
| `name` | `[package] name` of that version |
| `source`, `version`, `commit` | what an `eider.lock` entry records |
| `hash` | the tree hash, as in `eider.lock` |
| `manifest` | SHA-256 of that version's `eider.toml` |
| `eider` | the toolchain the version asks for (`"0.10"`, `">=0.10"`, `">=0.10, <0.12"`, a floor with or without a patch: `">=0.10.3"`; absent when the manifest has none) |
| `deps` | its git dependencies: name, source and minimum version |
| `uses` | the capabilities the compiler reported for the package when it was published |
| `yanked` | `null`, or `{"at": time, "reason": text, "level": "yanked"}` (see Yanking) |
| `published`, `by` | when the line was written, and the verified publisher claims |

Rules:

- A line is written once. Only `yanked` changes afterwards.
- A file is fetched whole, with `ETag` and `If-None-Match`. eider-pkg keeps a copy in
  `$EIDER_HOME/registry/`.
- A package that was never published through the registry has no index file. It still
  resolves by its git URL, and the log still covers it.
- `uses` and `deps` are for display and for search. eider-pkg does not trust them: it reads
  the manifest (checked against the log) and asks the compiler for the capabilities.
- The index is not itself in the log. What a wrong index can do is listed under Threats.

## Checksums

Two hashes per version, both already computable today:

- the **tree hash** of the export (`eider-pkg hash`), and
- the **manifest hash**, SHA-256 of `eider.toml`.

The manifest hash exists so that resolution can be checked without fetching trees.
Minimal version selection reads the manifest of every version a requirement names, and
most of those versions are not selected.

Two points of the tree hash must be fixed before it goes into a public log, because a log
entry cannot be corrected:

- It covers file paths and contents. It does not cover file modes. A package's files are
  read, never executed, by the toolchain, so this is accepted and written down.
- It does not define a symbolic link. The log refuses a version whose export contains one
  (or a path that is not valid UTF-8, or two paths that differ only in case). eider-pkg
  refuses the same when it publishes.

## The checksum log

The model is Go's checksum database (go.dev/ref/mod#checksum-database), which is the
design of Certificate Transparency applied to packages.

**Records.** One record per `(source, version)`, two lines:

```text
github.com/klxdev/eider-json 0.10.0 sha256-c5b0f23061f3015d32055acbfd4065f1db605e1afee09886e6560f1fb0f428e0
github.com/klxdev/eider-json 0.10.0/eider.toml sha256-<hex>
```

**Tree.** The records are the leaves of a Merkle tree, hashed as in RFC 6962: a leaf is
`SHA-256(0x00 || record)`, a node `SHA-256(0x01 || left || right)`. The log is append-only:
a record is never changed or removed.

**Signed tree head.** The size of the tree and its root hash, signed with the log's
Ed25519 key. `packages/eider/minisign.ei` already verifies Ed25519 signatures.

**Endpoints**, all static or cacheable:

| Path | Answer |
|---|---|
| `/latest` | the newest signed tree head |
| `/lookup/<source>@<version>` | the record's number, its two lines, and a signed tree head that includes it |
| `/tile/<height>/<level>/<n>` | a tile of tree hashes, immutable once full |

**Where records come from.** Asked for a `(source, version)` it does not have, the log
fetches the tag from the source itself, computes both hashes and appends the record. So
the log needs no publish step, covers every public repository, and the first asker cannot
choose what is recorded. A version published through the index is appended at publish
time.

**What eider-pkg does.** For every `(source, version)` it resolves that `eider.lock` does
not already pin:

1. Fetch the tag as today and compute the tree hash and manifest hash.
2. `lookup` the record. Verify the signature of the tree head with the compiled-in key.
3. Verify, from tiles, that the record is in that tree, and that the tree extends the
   last tree head this machine saw (kept in `$EIDER_HOME/sumdb/`). A log that drops or
   rewrites a record fails this check.
4. Compare the hashes. A difference stops the command and prints both hashes, the source
   and the commit. Nothing is written to the store or the lock.

A package that `eider.lock` already pins is not looked up. The lock is the project's own
record, and a build from a lock needs no network.

**What the log gives.** Everybody who resolves `json 0.10.0` gets the same bytes or an
error. A moved tag is an error for every new user, and visible to anyone who replays the
log. **What it does not give:** it does not say the code is good. That is `audit`, `vet`
and the capability grants.

**Private packages.** A lookup tells the log which package was asked for. Sources that
match `EIDER_NOSUMDB` (comma-separated patterns, `github.com/acme/*`), or `nosumdb` in
`$EIDER_HOME/config.toml`, are never sent to the log, the index or the proxy. They work as
packages work today. `EIDER_SUMDB=off` turns the log off for everything, and eider-pkg
says so on every command that would have used it.

**Split views.** A log could show different trees to different users. The consistency
check in step 3 makes that permanent for the log once started: it can never show either
user the other's tree again. Independent witnesses that co-sign tree heads close the rest.
They are not in the first version.

## The proxy

Serves immutable copies, by canonical source and version:

| Path | Answer |
|---|---|
| `/<source>/@v/list` | the versions it has, one per line |
| `/<source>/@v/<version>.info` | `{"version","commit","time"}` |
| `/<source>/@v/<version>.toml` | that version's `eider.toml` |
| `/<source>/@v/<version>.tar.gz` | the export: exactly the files the tree hash covers |

eider-pkg checks every answer against the log before it uses it, so the proxy is not
trusted. `EIDER_PROXY` is a comma-separated list tried in order, with `direct` meaning the
git source; the default is `https://proxy.eider.dev,direct`. The store keeps its layout: a
proxy download becomes `pkg/<name>-<hash16>/` like a git export.

A source that disappears stays buildable for everybody, because the proxy keeps what it
served. That is also the proxy's known cost (see Yanking, level `removed`).

## Yanking

A yank says "do not start using this version". Two levels:

| Level | Set by | Index | Proxy | Log |
|---|---|---|---|---|
| `yanked` | the publisher | flag, reason, time | still serves it | unchanged |
| `removed` | the registry's operators (malware, a legal order) | flag, reason, time | answers 410 | unchanged |

What eider-pkg does with a yanked version:

- **A lock that pins it keeps building.** `fetch` prints a warning with the reason.
  `audit` lists it.
- **`add` and `update` do not offer it.** "The newest version" means the newest that is
  not yanked and whose `eider` accepts the running toolchain.
- **Resolution does not skip it.** If the requirements of a graph select a yanked version,
  it is selected, with the warning, and the warning names the depender that requires it.
  Skipping would make a build depend on when it was resolved, which minimal version
  selection exists to prevent.
- A `removed` version that is not in the store or `.vendor/` cannot be fetched. The error
  gives the reason and the next version that is not yanked.

A yank can be undone by whoever set it. The log is never touched: the hash of a yanked or
removed version stays public, so a copy of it can still be recognised.

A security problem in a version is an advisory, not a yank. Advisories carry affected
ranges and functions, and `audit` checks reachability. Operators set `removed` only for
content that must not be distributed.

## Minimal version selection

Unchanged from today (`docs/site/tooling/eider-pkg.md`, "Resolution"):

- Every requirement reachable from the root is visited. For each package the highest
  *required* version is selected, not the newest available.
- The result depends only on the manifests in the graph. It does not depend on the time,
  on the index or on what else was published.
- A version rises only when a manifest asks for more. `eider-pkg update <name>` is that
  request: it rewrites the root's minimum to the newest acceptable version and resolves
  again.

What the registry adds:

- The manifests that resolution reads come from the proxy (`.toml`) or from git, and each
  is checked against the manifest hash in the log.
- `update` and `add` without `--version` ask the index for the versions. They skip yanked
  ones and those whose `eider` does not accept the running toolchain, and say which they
  skipped.
- When the selected version of a package does not accept the running toolchain, eider-pkg
  says so when it resolves, with the same wording as the compiler's E0811. It does not
  select another version.

Still one version of a package per graph. Whether two major versions may coexist is open
(see Open questions).

## Trusted publishing

Publishing means: a version gets an index line, with a verified statement of who made it.
The bytes are already covered by the log, which needs no publisher.

No account has a password or a token that can publish. A publish is authorised by an OIDC
token that the CI system issues to one workflow run.

`eider-pkg publish`, run in CI on a tag:

1. Checks the package: the manifest is valid, `version` equals the tag, the tree is the
   tag's commit with no other change, the export has no file the log would refuse, and the
   package builds and passes `eiderc caps`.
2. Asks the CI system for an OIDC token with the audience `index.eider.dev`.
3. Sends `POST /publish` with the source, the version and the token.

The index then:

1. Verifies the token's signature against the issuer's published keys, its audience and
   its expiry. Only issuers on the registry's list are accepted (GitHub Actions first).
2. Requires the token's claims to match the request: `repository` is the source, `ref` is
   `refs/tags/v<version>`, `sha` is the tag's commit.
3. Fetches that commit itself, computes the hashes, appends the record to the log if it is
   not there, and compares if it is.
4. Writes the index line, with the issuer, the repository's numeric id and the workflow
   path under `by`.

Because identity is the source URL, the token's `repository` claim is the authorisation.
There is nothing to configure on the registry and no ownership table to attack. One case
needs state: a repository name that is deleted and registered again by someone else. The
index stores the numeric `repository_id` and `repository_owner_id` of the first publish,
and refuses a publish from another id for the same URL until an operator has looked.

Yank and unyank use the same flow (`eider-pkg yank <version> --reason <text>`, run in a
workflow), so the right to yank is the right to run a workflow in the repository.

A source on a forge with no accepted issuer cannot publish. It still works by URL and the
log still covers it. Build provenance (Sigstore attestations for a version) can be added
to `by` later without changing the format.

## Threats

| Threat | What stops it |
|---|---|
| A tag is moved after release | The log has the first hash. Every new resolve fails; locked projects are unaffected. |
| A host serves different content to one user | Same. The user's hash differs from the log's. |
| The proxy serves wrong bytes | Every proxy answer is checked against the log. |
| The log rewrites or drops a record | The consistency proof against the cached tree head fails. |
| The log shows two users different trees | Detected once the two compare tree heads; witnesses later. |
| The log's key is stolen | A new eider-pkg release with a new key. Old tree heads stay checkable. |
| The index hides a yank, or lies about `deps` or `uses` | A hidden yank gives today's behaviour. `deps` and `uses` are not trusted. |
| A publisher's account is taken over | No long-lived token exists to steal. A new release from the real repository is still possible: grants stop one that needs new capabilities, `vet` stops an unreviewed one. |
| A repository name is taken over after deletion | The stored repository ids differ; the publish is refused. |
| A dependency starts using `net` | The capability grant. No registry is needed for this. |
| A name close to a known one | Identity is a URL. Search results show the source. |

## eider-pkg changes

| Area | Change |
|---|---|
| `eider.toml`, `eider.lock` | none; a lock entry already has the source, the commit and the hash |
| `fetch`, `add`, `update` | the log check for versions the lock does not pin; proxy before git; yank warnings |
| `add <name>` with no source | asks the index, lists the sources, writes the `git` URL |
| `publish`, `yank` | new, for CI |
| `audit` | also lists yanked and removed versions in the lock |
| store | `$EIDER_HOME/sumdb/` (tree heads, tiles), `$EIDER_HOME/registry/` (index files) |
| environment | `EIDER_SUMDB`, `EIDER_NOSUMDB`, `EIDER_PROXY`, `EIDER_INDEX` |
| `--offline` | unchanged: no service is contacted, and a version the lock does not pin is an error |

## Order of work

1. **Fix the tree hash rules** (links, case, encoding) in eider-pkg, before anything is
   logged.
2. **The log**, and the check in eider-pkg. It needs one signing key and static storage.
   It covers every public package from the first day, with no action by their authors.
3. **The index and `publish`** with one OIDC issuer. `add <name>`, toolchain filtering.
4. **The proxy.**
5. **Yanking** in the index and in eider-pkg's messages.
6. Witnesses, attestations.

`eider-pkg audit` exists. Reproducible builds checked in CI, the other part of #33, are
not designed here.

## Open questions

- **Major versions.** One version of a package per graph means two dependers that need
  `2.x` and `1.x` of one package cannot be combined. Go puts the major version in the
  path. Before 1.0 of the libraries this does not come up; it must be decided before it
  does.
- **Who runs the log.** A log is only worth its operator's independence from the hosts it
  watches. Running it next to the index is the simple start.
- **Other forges.** Each needs its issuer added, and its notion of a repository id.
- **Retention.** Whether the proxy keeps every version for ever, and what `removed` means
  for mirrors of the proxy.
- **Index authenticity.** Signing index files with a registry key would close the "hidden
  yank" row. It adds a second key to manage.
