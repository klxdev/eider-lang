# Compatibility and migration

What you can rely on when you upgrade Eider, and the command that brings code forward.

## The promise

Eider's version is `MAJOR.MINOR.PATCH` ([Versions and releases](releases.md)). A package says
which toolchain it is written for with `eider = "MAJOR.MINOR"` in its `eider.toml`; that
MAJOR.MINOR is its *series*. A package can instead state a floor (`eider = ">=0.10"`), with
or without a ceiling (`eider = ">=0.10, <0.12"`), when it builds on more than one series.
A floor may name a patch (`eider = ">=0.10.3"`) when the package uses something a patch
release added.

| Upgrade | What can change |
|---|---|
| PATCH (`0.9.0` to `0.9.1`) | Nothing that compiled stops compiling, and nothing changes meaning. Fixes only. |
| MINOR before 1.0 (`0.9` to `0.10`) | The language, std and the tools may break code, under the rules below. |
| MINOR from 1.0 (`1.2` to `1.3`) | Additions only. Code written for `1.2` compiles and means the same. |
| MAJOR | Not planned. Breaking changes after 1.0 arrive as editions (below). |

Rules for every release that breaks something:

1. **It is written down.** The changelog entry of the change says what stops compiling or
   changes meaning, and what to write instead.
2. **The compiler says it too.** Code that the change breaks gets an error that names the new
   form. Where the rewrite is mechanical, the error carries a fix, and `eiderc migrate`
   applies it.
3. **Old and new overlap where they can.** When both forms can be accepted at once, the old
   one keeps working for at least one MINOR release after the new one arrives (quoted
   imports have been accepted next to dotted ones since 0.6).
4. **The ecosystem is built first.** A release is made only after every repository of the
   project (the tools, the libraries, the examples) builds and passes its tests with the
   release candidate. `scripts/release.sh` runs that check; a release with a failing
   repository is not published.
5. **Nothing changes silently.** A program that compiles with the old and the new toolchain
   means the same with both. A change of meaning without a compile error is a bug, and is
   fixed in a PATCH.

A toolchain builds one series. A package whose `eider` key names another series, or a range
the toolchain is outside, is error E0811, so a dependency written for an older series is
found when it is loaded, not when it misbehaves.

A floor without a ceiling (`eider = ">=0.10"`) says the package expects to build on every
later toolchain. Before 1.0 that can turn out wrong, since a MINOR may break code. The
package is then not refused; it fails where the change is, and the first error in it carries
a note naming the floor and the toolchain. Use the plain form or a ceiling when a build
that stops at the manifest is preferred to one that stops in the source.

A PATCH release may add to std and the tools (it breaks nothing), so a package can need a
patch: it uses a function that 0.10.3 added, and on 0.10.2 its users would get an "unknown
function" error in the package's source. The floor then names the patch,
`eider = ">=0.10.3"` or `eider = ">=0.10.3, <0.12"`, and an older toolchain is refused with
E0811 at the manifest. The patch counts in the floor's own series only: `">=0.10.3"` accepts
0.10.3, 0.10.4 and 0.11.0, and refuses 0.10.2. Only a floor names a patch: the plain form
stays one MAJOR.MINOR and a ceiling stays `<A.B`. Toolchains 0.10.2 and older do not know
this form and refuse it with E0811 ("not a toolchain version or range"), which is still an
error at the manifest line and not in the source.

## Editions

Before 1.0 the series is the edition: there is one language per MINOR, and `eiderc migrate`
takes code from one to the next.

From 1.0 the language no longer breaks inside a MAJOR. A change that would break code ships as
an *edition*: a package opts in with an `edition` key in its `eider.toml`, a toolchain keeps
compiling every edition of its MAJOR, and packages of different editions work together in one
program, because an edition changes how source is read, not what a compiled package is. An
edition is opened only for changes that `eiderc migrate` can apply for you. The details
(the key's values, how often an edition may open) are decided with 1.0 and are not in the
toolchain today.

## `eiderc migrate`

```sh
eiderc migrate src/main.ei        # print the file as this toolchain wants it
eiderc migrate --check .          # list the files that would change (exit 1 if any)
eiderc migrate --write .          # rewrite them in place
```

`migrate` applies every rewrite that is safe to repeat, in a fixed order, to a file or to
every `.ei` file under a directory (`target`, `.git`, `.vendor` and `node_modules` are
skipped). Run it after upgrading; a file that is already current is left untouched, so it can
run in CI with `--check`.

| Rewrite | From | To |
|---|---|---|
| attributes | `@name(...)` | `@[name(...)]` |
| imports | `import "std/bytes"` | `import std.bytes` |

One older rewrite is not part of `migrate`, because it must run exactly once:
`eiderc migrate-strings` gives string literals written before interpolation (0.5) their old
meaning. `eiderc migrate-imports` and `eiderc migrate-attrs` remain as the single steps, with
`--json` for editors.

After `migrate`, run `eiderc check`: errors that remain are changes without a mechanical
rewrite, and each says what to write instead.
