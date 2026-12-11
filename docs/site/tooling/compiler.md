# The compiler: eiderc

`eiderc` compiles Eider to LLVM IR and builds it with clang (17 or newer; see
[The LLVM backend](llvm.md)). In a checkout, run it as
`scripts/ei`, which builds `target/eiderc` from the seed (`seed/eiderc.wasm`) when needed and passes every
argument on. This page lists every command, option and environment variable, as
`compiler/main.ei` defines them (`scripts/ei --help` prints the same list).

## Usage

```text
eiderc <command> <file.ei> [options]
```

Options may come before or after the command and the file. The first word that isn't an
option is the command, the second the file; a third is an error. An unknown option, an
unknown command, a missing file argument, an option missing its value, or a file that
can't be read is a usage error: a one-line `eiderc:` message (plus a pointer to `--help`)
and exit code 2. With no arguments at all, eiderc prints its usage to stderr and exits 2.

## Commands

### Building and running

| Command | What it does |
|---|---|
| `check <file>` | Type-check the program (the file and everything it imports). Prints `ok`, or the errors and exits 1. With `--json`, prints nothing on success. |
| `build <file> [-o out] [-l lib] [-g]` | Compile to a native executable at `-O2`. The output is `-o`'s path, by default the file's stem in the working directory. Prints nothing on success. |
| `build --lib <file> [-o name]` | Build `lib<name>.a`, `lib<name>.so` and `<name>.h` from the file's `export fn`s (in `-o`'s directory, else the working directory; `name` defaults to the file's stem) and print `built <a>, <so>, <h>`. The library contains the Eider runtime and the C core. See [FFI](../guide/ffi.md). |
| `build --wasm <file> [-o name]` | Build `<name>.wasm`, `<name>.d.ts` and `<name>.js` and print `built <wasm>, <d.ts>, <js>`. Needs clang with the wasm32 target and `wasm-ld`. See [WebAssembly](../guide/wasm.md). |
| `build --wasm-core <file> [-o out.wasm]` | Build a program (with `main`) as a WebAssembly *core module*: it exports `_start` and imports only the C core's functions (`env.ec_*`), so a host linking `core/eider_core.c` runs it with files, arguments, the environment and processes as a native program has them. This is how the compiler's seed is made (`seed/README.md`). |
| `run <file> --watch [...]`, `test [<file>] --watch [...]` | Run again whenever a file the program loads changes. See [Watching](#watching). |
| `run <file> [--release] [-l lib] [--] [args...]` | Build (`-O0`, or `-O2` with `--release`) and run the program with `args`; exits with the program's exit code (128 + n if it was killed by signal n). Words after the file that aren't options go to the program, and so does everything after `--` (`eiderc run server.ei -- --port 80`). `run --lib` and `run --wasm` only build, like `build`. |
| `test <file> [--release] [-l lib]` | Build the file with a test driver and run its `test` blocks: one `test <name> ... ok` or `FAILED` line each, then `N tests, M failed`; exits 1 if any failed. `--lib` and `--wasm` are ignored. |
| `test <file> --filter NAME [--bench] [--fuzz N]` | Run only the test blocks whose name contains `NAME` (the others are counted as filtered out), and pass `--bench` and `--fuzz N` to `std/testing`'s `bench` and `fuzz` (see [Testing](../guide/testing.md#filters-tables-benchmarks-and-fuzz-targets)). With no file, the options go to every file of the package. The settings reach the program as `EIDER_TEST_FILTER`, `EIDER_TEST_BENCH` and `EIDER_TEST_FUZZ`. |
| `test [<file>] --coverage [--lcov FILE]` | Run the tests as above, then print which lines of the package's modules (the test file's package, not std or dependencies; `test` blocks excluded) they ran: one row per file with `ran/lines`, the percentage and the lines no test ran, and a total. `--lcov FILE` also writes an lcov tracefile (and implies `--coverage`). With no file, one report covers the whole package. `--coverage-functions` adds a row per function (the lines run of each; `FN`/`FNDA` records are in the lcov file either way), and `--coverage-min PERCENT` makes the run exit 1 when the total is below `PERCENT`; both imply `--coverage`. See [Testing](../guide/testing.md#coverage). |
| `test --compile-fail [<dir>]` | Run a compile-fail suite: every `<dir>/fail/*.ei` must fail with the code and position in its `// expect: CODE LINE:COL` header (and its fix, if any, must not lead back to the same error), every `<dir>/pass/*.ei` must compile. Default `<dir>`: `tests/checks`. Exits 1 if any case failed. See [Testing](../guide/testing.md#compile-fail-tests). |

### Inspecting

| Command | Prints |
|---|---|
| `emit-header <file> [--wasm]` | The C header for the file's `export fn`s (the file is checked as a library). With `--wasm`, the `.d.ts` and the JavaScript loader, separated by a `\x01` byte. |
| `lex <file>` | The tokens, one per line: `line:col-endcol kind [value]`. |
| `parse <file> [--all-errors]` | The syntax tree. With `--all-errors`, every syntax error as a JSON line, then the tree with its error nodes (exit 1 if there were errors). |
| `ir <file>` | The typed intermediate representation the LLVM IR (and the C) is generated from. |
| `emit-llvm <file> [--test] [--lib] [--wasm]` | The LLVM IR that `build`, `run` and `test` compile (`--test`: with the test driver, as `test` builds it; `--lib`: as a library, with entry points for the exports; `--wasm`: as a WebAssembly module). See [The LLVM backend](llvm.md). |
| `caps <file>` | Each package's capability use, one JSON line per (package, capability), with the first function that uses it: `{"package":..., "dir":..., "cap":"fs", "kind":"uses", "fn":"save", "file":"notes.ei", "line":4, "col":70}`; `kind` is `uses`, `extern` or `unsafe`. Imports that can't be loaded are left out silently. See [Capabilities](../guide/capabilities.md). |
| `expand <file> [<name>] [--ir]` | The function instances whose body used comptime reflection (`comptime for`, `comptime if`) as Eider source: for a `@[derive]`d method, what it became for each type, with the loops over the fields unrolled, under a comment naming the call that asked for the instance. With `<name>`, every function whose name contains it (`expand file.ei Point.enc`). `--ir` prints the typed IR instead. Exits 1 when nothing matches. An error inside such a specialization names the iteration, the specialization and the call that asked for it (`help: in the comptime for iteration over field y of Point; while specializing Point.enc; requested by the call at app.ei:15:5`). See [Reflection](../reference/reflection.md#reading-a-specialization). |
| `fmt [--write\|--check] <file\|dir>` | The file in the canonical layout; `--write` rewrites in place, `--check` lists the files that would change. See [Formatting](#formatting). |
| `lint [<file>] [--json] [--deps] [--deny\|--warn\|--allow <lint\|group\|all>]... [--list]` | The lints of the file's package, in the form of diagnostics (`warning[unused_uses]: ...`, `error[...]` for a denied lint), with machine-applicable fixes where there is one; `--json` prints one JSON object per finding (`lint`, `level`, `span`, `message`, `help`, `fix`). With no file it lints the package in the current directory (its entry module); a library module or package with no `main` is linted like a program. Levels come from `[lints]` in the package's `eider.toml` and the options, which are applied after it; `--list` prints every lint with its group and default level. Exits 1 if a denied lint was hit, 2 for an unusable `[lints]`. The code must check first. See [Lints](#lints). |
| `ide <file> [--overlay <path> <text>]...` | The analysis an editor uses (`compiler/ide.ei`): files, diagnostics, symbols with their spans and types, references, and the type at each expression. `--overlay <path> <text>` (repeatable) analyses `<path>` as if it contained the contents of the file `<text>`, for unsaved buffers. |

### Migrating code

| Command | What it does |
|---|---|
| `migrate [--write\|--check] <file\|dir>` | Every rewrite that is safe to repeat (quoted imports, bare `@name(...)` attributes), printed, written in place, or listed. See [Compatibility and migration](compatibility.md). |
| `migrate-strings <file> [--json] [--portable]` | Print the file (`.ei`, or a `.md`'s eider code blocks) with each string literal that has a brace rewritten to mean what it meant before literals interpolated: a raw string when it has no backslash, else with its braces doubled; `--json` prints the fixes, `--portable` writes the braces as `\x7b`/`\x7d`. `scripts/migrate-strings.sh` runs it over files and directories |

### Help and version

`help`, `--help` and `-h` print the usage to stdout and exit 0. `version` and `--version`
print `eiderc <version>` (for example `eiderc 0.8.1`) and exit 0: the toolchain's version, from
`VERSION` at the root of eider-lang, which also versions core, std, eider-pkg and eider-doc
(see [Releases](releases.md)). Programs can read it too: `import core.version` has
`version.VERSION` (`"0.8.1"` in 0.8.1), `MAJOR`, `MINOR`, `PATCH` and `SERIES` (`"0.8"`).

### The target: `sys.ARCH` and `sys.OS`

`import core.sys` has two `str` constants that say what the program is built for:

| Constant | Values |
|---|---|
| `sys.ARCH` | `"x86_64"`, `"aarch64"`; `"wasm32"` in a `--wasm` or `--wasm-core` build |
| `sys.OS` | `"linux"`, `"macos"`; `"none"` in a WebAssembly build |

The compiler fills them in: with [`--target`](cross.md) they name the target, not the build
machine. They are ordinary constants, so pure code can read them (no capability, no child
process), and a [`comptime if`](../reference/reflection.md#choosing-code-at-compile-time) on one
compiles only the branch for this target:

```eider
import core.sys

fn docker_arch() -> str {
    comptime if sys.ARCH == "aarch64" { "arm64" } else { "amd64" }
}

fn main() uses io {
    print("{sys.ARCH} on {sys.OS}: {docker_arch()}")
}
```

## Options

| Option | Commands | Meaning |
|---|---|---|
| `-o <path>` | `build` | the output file (for `--lib` and `--wasm`, the output name: files are made next to it) |
| `-l <lib>` | `build`, `run`, `test` | link the C library `<lib>` (repeatable) |
| `--release` | `run`, `test` | compile at `-O2` instead of `-O0` |
| `-j <n>` | `build`, `run`, `test` | compile at most `n` units at once (default `$EIDER_JOBS`, else one per CPU the process may use) |
| `--sandbox`, `--no-sandbox` | `build`, `run` | apply the [runtime sandbox](../reference/capabilities.md#the-runtime-sandbox-opt-in) when the program starts (Linux); `--no-sandbox` overrides `sandbox = true` in `eider.toml`. Not with `--lib`, `--wasm`, `--test` or `--profile` |
| `--lib` | `check`, `emit-llvm`, `build`, `run` | treat the file as a library: no `main`, at least one `export fn` |
| `--wasm` | `check`, `emit-header`, `build`, `run`, `emit-llvm` | treat the file as a WebAssembly module (implies `--lib`; exports take and return integers and `bool`; no threads) |
| `--wasm-core` | `build`, `check`, `emit-llvm` | build the program as a WebAssembly core module (see `build --wasm-core`) |
| `--test` | `build`, `emit-llvm` | include the test driver: `build --test` writes the program `eiderc test` would run (it takes `EIDER_TEST_FILTER`), for a debugger |
| `--compile-fail` | `test` | run a compile-fail suite (`<dir>` instead of a file) |
| `--coverage`, `--lcov FILE` | `test` | report line coverage; write an lcov tracefile (see [Testing](../guide/testing.md#coverage)). `--coverage-data FILE` is what a package run gives each file's run: it writes the file's lines there instead of printing |
| `--coverage-functions`, `--coverage-min PERCENT` | `test` | the coverage report with a row per function; exit 1 when the total line coverage is below `PERCENT` (0 to 100, at most one decimal). Both imply `--coverage` |
| `--watch` | `run`, `test` | rebuild and run again when a file changes (see [Watching](#watching)) |
| `--no-opt` | `build` | compile at `-O0`, as `run` and `test` do (the watch uses it) |
| `--target <triple>` | `build`, `emit-llvm` | build a static executable for `x86_64-linux-musl` or `aarch64-linux-musl` (with `--object` also the `-linux-gnu` triples); the default is `[build] target` in `eider.toml`, and `--target host` is this machine; see [cross-compiling](cross.md) |
| `--object` | `build` | stop at the program's object file (`<file>.o`, or `-o`): nothing is linked; see [cross-compiling](cross.md#an-object-to-link-on-the-target) |
| `--ir` | `expand` | print the typed IR of the specializations instead of Eider source |
| `--write`, `--check` | `fmt` | rewrite the files in place; list the files whose layout would change (see [Formatting](#formatting)) |
| `--json` | every command that reports errors | diagnostics as JSON, one object per line on stdout |
| `--max-errors <n>` | every command that reports errors | show at most `n` errors (default 100; `0` shows all) |
| `--all-errors` | `parse` | every syntax error, then the tree |
| `--overlay <path> <text>` | `ide` | read `<path>` from the file `<text>` |
| `-g` | `build`, `run`, `test` | DWARF debug information for the `.ei` files |
| `--sanitize[=address,undefined\|thread]`, `--race` | `build`, `run`, `test` | build with AddressSanitizer and UBSan (the default), the listed sanitizers, or ThreadSanitizer (`--race`); see [Debugging](#debugging) |
| `--` | `run` | every argument after it goes to the program, even one that looks like an option |
| `--help`, `-h` | | print the usage and exit |
| `--version` | | print `eiderc <version>` and exit |

## Lints

`eiderc lint` runs checks that are not errors: code that is legal but probably not what was
meant, or more than it needs. A lint has a name, a group and a default level.

| Lint | Group | Default | Finds |
|---|---|---|---|
| `unused_uses` | `caps` | warn | a capability in a function's `uses` that its body never needs (a closure counts for the function that makes it; methods of trait impls are not checked, since the trait fixes their signatures). The fix rewrites the `uses` clause without it: least privilege, in the editor |
| `undeclared_ffi` | `caps` | warn | an `extern "c"` function in a package whose `eider.toml` has no `[ffi]` table: add one listing the C symbols the package binds (the compiler then rejects any other, E0814). `core` and `std` are not held to it |
| `unused_result` | `correctness` | warn | a `Result` computed in a statement and dropped; write `let _ = f()` to drop it on purpose |
| `needless_copy` | `perf` | warn | `.copy()` of a value that is already fresh (a call's result or a literal) |
| `escape_copy` | `perf` | warn | a write that copies a whole buffer because the variable's value was copied earlier, without `.copy()`, and the two still share it: stored in a field or a collection, passed to a constructor, kept as an earlier argument of the same call, or being iterated by the `for` the write is in. Reported at the write, naming the line of the copy. The usual fix is to move the value with `.take()` where it is stored, or to write after the loop |
| `ref_cycle` | `correctness` | warn | a record or enum that can hold a `Ref` leading back to a value of its own type (directly, or through other types, Lists, Maps and Options). Values linked in a cycle are never freed. Reported once at the field, for the type; a generic type is reported for one of its instances |

A level is `allow` (not reported), `warn` or `deny` (reported; the exit code is 1). A package
sets them in `eider.toml`; a setting names a lint, a group, or `all`, a lint beats its group
and a group beats `all`, and `--deny`, `--warn` and `--allow` on the command line come after
the file:

```toml
[lints]
all = "warn"
unused_uses = "deny"
needless_copy = "allow"
```

`@[allow(unused_uses)]` before a function, an `impl` or a `trait` silences a lint (or a group,
or `all`) inside it; an unknown name is E0821. Only the modules of the entry file's package
are reported, unless `--deps` is given: then the findings in its dependencies follow (not `core`
and `std`). A dependency's own `[lints]` decide what is allowed there, but a `deny` in it is its
author's rule for their own builds and is reported here as a warning; the levels on the command
line apply after it, so `eiderc lint --deps --deny correctness` fails on a dropped `Result` in any
package of the program. The compiler's own package denies `unused_uses`
(`compiler/eider.toml`), and `scripts/verify.sh` runs it. The analyzer shows the findings as
hints through the `lints` of `eiderc ide`, with the same fixes.

## Formatting

```text
eiderc fmt <file.ei>            print the file in the canonical layout
eiderc fmt --write <file|dir>   rewrite the files in place; prints `formatted <path>` for each that changed
eiderc fmt --check <file|dir>   print the path of each file that would change; exit 1 if there is any
```

With a directory, `--write` and `--check` take every `.ei` file under it (`eiderc fmt --write .`),
skipping `target`, `.git`, `.vendor` and `node_modules`. A file that is already formatted is not
touched. There is no configuration: the layout is the one below, and formatting is idempotent.
`--write` and `--check` exclude each other, a directory needs one of them, and a file that is
refused (below) is reported on stderr (`eiderc: fmt: <path>: <why>`) and makes the exit code 1 while
the other files are still done.

It fixes layout that has no meaning and nothing else: the indentation (four spaces per open
bracket, four more on a continuation line), runs of spaces between tokens, trailing white space,
tabs, CRLF, blank lines (at most one in a row), the newline at the end. Tokens, comments and
strings are copied byte for byte and no space is added or removed between tokens, so line breaks
and the spacing inside a line stay yours. A `"""` multi-line string is one token: the line it
starts on is indented like any other, and its lines (text, and the indentation of its closing
line that the string removes) stay exactly as written.

It checks its own work: the output must lex to the same tokens as the input and formatting it
again must change nothing, else it prints an error (`internal error: ...`, exit 1) and no text.
A file with a lexing error is refused. `tests/fmt/run.sh` runs it over every `.ei` file of the
repository, compares diagnostics before and after, fuzzes the layout (random indentation,
tabs, CRLF, trailing white space) and tests `--write` and `--check`.

In an editor, eider-analyzer answers `textDocument/formatting` with the same layout (see
[Editors](editors.md)); with another client, `eiderc fmt --write %` on save does it.

## Watching

`eiderc run --watch app.ei [args]` builds the program, starts it, and when a file it loads changes
stops it (SIGTERM, SIGKILL after three seconds) and builds and starts it again. It builds at `-O0` like
`run` (`--release` for `-O2`), takes the options of `run` (`-l`, `-g`, `--crypto`, `-j`, and the program's
arguments after the file or `--`), and prints what it does on stderr with a `[watch]` prefix:

```text
[watch] sub/msg.ei changed; rebuilding
[watch] the program exited with code 0; waiting for a change
[watch] the build failed; waiting for a change
```

`eiderc test --watch [file]` runs the tests, and again whenever a file changes: after a run it waits (a run in
progress is never interrupted, and a change made during it starts the next run at once). With no file it runs the
package's tests as `eiderc test` does and watches every `.ei` file under the current directory, and `--filter`,
`--bench`, `--fuzz`, `--coverage`, `--coverage-functions`, `--coverage-min` and `--lcov` are passed on.

What is watched is what the compiler loaded: the entry file's modules (imports, dependencies and the standard library
included), the directory of each (so a new file is noticed), and `eider.toml` and `eider.lock`. Files are polled by
modification time every 200 ms and a change is waited on for 100 ms more, so an editor's burst of writes is one restart.
The set is read again at every restart, so a new import is watched from then on. A build that fails prints its errors and
the watch waits for the next change. Ctrl-C (SIGINT) and SIGTERM stop the program and end the watch (exit 130 and
143). `eider run --watch` and `eider test --watch` are the same commands.

## Debugging

See [Debugging](../guide/debugging.md) for sessions; in short:

`-g` gives gdb and lldb the `.ei` files and lines, with the types of your variables (records,
enums, `String`, `List`, `Map`). A `-g` build is best run at `-O0` (`run` is).

The debug information describes a `String` as `{p, len, cap}`, a `List[T]` as `{d, len, cap}`
and a `Map` as `{k, v, s, len, cap, used}`; an enum's `tag` is an enumeration of its variants,
so `print shape` says `Circle`, not `1`. The toolchain's `debug/` directory has scripts that
print them the way you wrote them:

```text
(gdb) source <toolchain>/debug/eider_gdb.py
(gdb) print names_list
$1 = List[String] of length 1 = {"a"}
(gdb) print shape_arg
$2 = Circle = {centre = {px = 4, py = 5}, radius = 2}

(lldb) command script import <toolchain>/debug/eider_lldb.py
```

(The scripts are tested against values shaped like the debug information; the repository's
tests don't run gdb or lldb.)

`--sanitize` builds the program, the runtime and the link with AddressSanitizer and
UndefinedBehaviorSanitizer; `--sanitize=thread` or `--race` with ThreadSanitizer (it can't be
combined with address). They are the same as `EIDER_CFLAGS="-fsanitize=address,undefined"`
(`-fsanitize=thread`) with `-g` and `-fno-omit-frame-pointer`, and need a compiler that links the
sanitizer (clang or gcc: `CC`). Add `-g` for reports that name `.ei` lines.

What each sanitizer checks:

| Sanitizer | The code the compiler generates from your program | The C runtime (`core/`) and C libraries built with the flag |
|---|---|---|
| `address` | every load and store, the stack variables and the program's constants: a use after free, an access past the end of an allocation, a double free, and leaks when the program ends | the same |
| `thread` | every load and store: a data race between two threads or tasks | the same |
| `undefined` | nothing: clang inserts these checks while it compiles C, and the program reaches clang as LLVM IR. The language's own checks cover the same ground and are always on: integer overflow, division by zero, shifts, conversions and indexing trap | every check of clang's UndefinedBehaviorSanitizer |

Since 0.10.6 every function of the program carries the sanitizer's attribute in the IR, which is
what makes clang instrument it; up to 0.10.5 `address` and `thread` checked only the C runtime,
the calls into libc and what the allocator itself can see (a double free, a leak). The same
holds for `EIDER_CFLAGS`: `-fsanitize=address`, `thread`, `memory` or `hwaddress` there (a
comma list too; a later `-fno-sanitize=` takes one away) puts the attribute on every function,
and a build without one is unchanged. `memory` and `hwaddress` are passed through for those
who have a toolchain for them; the project does not test them.

An instrumented program is slower and larger (measured on the compiler itself, built with
`--sanitize=address` at -O2: about 4 times the run time and 3.4 times the binary; with
`--race` about 5 and 1.7), its frames are larger, and `main` runs on an 8 MiB stack unless
`EIDER_MAIN_STACK` says otherwise, so a recursion that fits in a plain build can overflow the
stack in a sanitizer build. A leak
report after a trap that `Task.catch` contained is expected: the frames a contained trap
abandons are not dropped ([memory safety](../../design/memory-safety.md), "Outside the claim");
`ASAN_OPTIONS=detect_leaks=0` turns the leak check off.

## Diagnostics

The compiler reports every independent error it finds, in the order found, each with a
stable code (`E0001` to `E0811`), its position (line and column, columns counting Unicode
scalar values), a message, often a `help:` line and often a machine-applicable `fix:`:

```text
error[E0201]: call to `print` requires capability `io`
  --> main.ei:2:5
  |
2 |     print("hi")
  |     ^
  fix: at 1:11 delete 0 insert " uses io"
error: 1 error
```

Human output goes to stderr and ends with `error: N errors`; when more than
`--max-errors` were found, a final note says how many were left out. With `--json` each
diagnostic is one line on stdout:

```json
{"error":"E0308","span":{"file":"e1.ei","line":7,"col":12},"message":"can't call `push` on `orders` while `o` refers into it","help":"`o` is used after this change, which may free, move or replace what it refers to; use it before the change, or bind a copy with `.copy()`","fix":{"at":{"line":6,"col":22},"delete":0,"insert":".copy()"}}
```

A diagnostic can also carry a `note:` line (`"note"` in JSON), a remark about the
circumstances and not about the code: the first error in a package that states a toolchain
floor (`eider = ">=X.Y"`) and fails on a newer toolchain names both
([E0811](../reference/errors.md#e0811)).

A fix is an insertion and a deletion at one position; applying it never produces the same
error again (the compile-fail suite checks every fix). Nothing is compiled to C after an
error.

At run time, a trap prints `eider: runtime error: <what> (<file>:<line>)` to stderr and
exits 101.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | success |
| 1 | the program has errors (`check`, `build`, ...), a test failed, or a compile-fail case failed |
| 2 | usage error, a file that can't be read, or no toolchain found |
| 3 | the C compiler failed (the C is kept in the work directory), or another internal failure |
| other | `run` and `test` pass on the program's own exit code (101 for a trap) |

## Environment

| Variable | Meaning |
|---|---|
| `CC` | the C compiler (default `cc`); gcc and clang are both tested |
| `EIDER_CFLAGS` | extra C compiler flags, split at spaces (for example `-fsanitize=address,undefined`) |
| `EIDER_CACHE` | `off`, or the cache directory (default `$XDG_CACHE_HOME/eider`, else `~/.cache/eider`) |
| `EIDER_CACHE_MAX` | the cache's size limit: bytes, or with `K`, `M` or `G` (powers of 1024); default `5G`, `0` for none |
| `EIDER_JOBS` | parallel compile jobs when there is no `-j` |
| `EIDER_LLVM_UNITS` | `0`: build the LLVM module as one unit instead of one per module |
| `EIDER_MANIFEST` | `0` (or `off`): no program manifest; a build of an unchanged program loads and checks it again and then finds its objects and the linked program in the cache ([the cache](#the-cache)) |
| `EIDER_ROOT` | the toolchain, the directory holding `core/` and `std/` (default: the nearest directory above the eiderc binary, symlinks resolved, that holds `core/eider_rt.h`, else the same search from the working directory) |
| `EIDER_SYSROOT` | where `build --target` looks for the target's C library, kernel headers and compiler runtime ([cross-compiling](cross.md#where-the-c-library-is-looked-for)) |
| `WASM_CC` | the clang used by `build --wasm` and `--wasm-core` (default `clang`) |
| `EIDER_LLVM_CC` | the clang that compiles the LLVM IR of `build`, `run` and `test` (default `clang`; LLVM 17 or newer) |
| `EIDER_LLVM_FLOAT` | `f0x` or `hex` forces the spelling of float constants in the IR; by default `f0x` when that clang is LLVM 23 or newer, else `hex` ([the LLVM backend](llvm.md#clang-versions)) |
| `EIDER_HOME` | where package imports find git packages fetched by eider-pkg (default `~/.eider`) |
| `TMPDIR` | work directories when neither the cache nor `<root>/target/tmp` is writable |

## The cache

`build`, `run` and `test` compile a program as units: one per module of the LLVM IR, the
generic instances in 16 shards, one for the per-type glue and `main` and the C core's two
sources, in parallel (`-j`); each unit's object is cached by a SHA-256 of everything that
affects it: its text, the headers it includes, the compiler (clang or `$CC`) and its version,
the flags and `EIDER_CFLAGS`. After an edit only the edited module's unit is compiled again.
The linked program is cached too, by its objects and the `-l` libraries, so running an
unchanged program again runs neither the compiler nor the linker. A library found along an
`-L` directory you gave (or named by its path) is in the key by what it holds, so rebuilding
your own C library links the program again. Entries appear atomically,
so concurrent builds into one cache are safe. System libraries (those the linker finds itself)
and system headers are known by name only: after changing one, run with `EIDER_CACHE=off` or
`eiderc cache clean`.

The front end (parsing and checking) is whole-program, and it runs whenever something changed.
For a program that did not change it does not run at all: a build leaves a **manifest** in the
cache beside the program it linked, the list of everything the front end depended on. That is
every file it read, with a SHA-256 of its contents: the source files, the modules of `std` and
`core` and of packages, the files and directories of `comptime embed` and `embed_dir`, each
`eider.toml` and `eider.lock`; and every place it looked and found nothing, such as a directory
above a source file that has no `eider.toml`, or a `.vendor` copy of a package that is not
there. The next `build`, `run` or `test` of the same file with the same options, from the same
directory, with the same toolchain and the same eiderc, reads those files again and compares.
When nothing differs, it takes the linked program from the cache; the compilers' versions,
`CC`, `EIDER_CFLAGS`, the C core and the libraries are checked as on every build, since they
are part of the program's key and not of the manifest. Anything else is a full build: a
changed or new file, another option, another directory, a manifest that is damaged, a program
that the cache no longer holds. So the result is the one a full build gives, to the byte; what
changes is the time: for a program the size of eiderc itself, from about 0.9 s to under
0.1 s on a local disk (measured in docs/compiler.md, "Compile speed"). A build prints the same either way: an error stops a build before any manifest is
written, and a build that succeeds prints nothing (the lints are `eiderc lint`'s).

`EIDER_MANIFEST=0` turns the manifest off: nothing is recorded and nothing is taken from one.
`build --lib`, `--wasm`, `--object`, `test --coverage` and `test` of a whole package's directory
(which runs `eiderc test` for each file, each with its own manifest) don't keep one.

The cache stays under `EIDER_CACHE_MAX` (default 5 GiB): after a build that added entries
(at most every 15 minutes), the least recently used entries are removed until it is under
90% of the limit; nothing used in the last 10 minutes is removed. `eiderc cache size` prints
what each kind of entry takes, `eiderc cache trim` applies the limit now, and `eiderc cache
clean` removes every entry. Manifests count and go like the other entries; when a program is
taken by its manifest, its objects are marked used at most once in five minutes.

## Compile times

The front end takes about 50 ms for a 3,000-line program; clang dominates a build. That is
why `run` and `test` use `-O0` and `build` uses `-O2`, and why the IR is built in cached,
parallel units ([the LLVM backend](llvm.md)).

## The bootstrap

eiderc is written in Eider (`compiler/`). It is committed compiled to WebAssembly,
`seed/eiderc.wasm`, with `seed/wasm2c.c`, a small translator from WebAssembly to C, so
building it needs only a C11 compiler:

```sh
cc -std=c11 -O2 -o wasm2c seed/wasm2c.c
./wasm2c seed/eiderc.wasm -o eiderc.c
cc -std=c11 -O1 -pthread -o eiderc eiderc.c core/eider_core.c
```

That compiler (stage0) checks programs and emits LLVM IR; with clang it builds `compiler/`
natively, which is what `scripts/ei` does. `sh scripts/selfhost.sh` builds stage0, then the
compiler with it, then with itself, and checks that the last two emit identical LLVM IR and
build identical seeds (`SELF-HOSTED`); `--seed` writes the new seed after a compiler change,
and `--from-seed` checks that the seed is current. The compiler may only use language features the committed seed supports, so a feature
lands in `compiler/` first and is used there only after the seed is regenerated. The seed in 0.8.1
is current: it accepts `Ref[T]`, labeled loops, `Default` and method chains across lines
(checked with a stage0 built from it on `compiler/tests/run/{refs_conflict,labels,defaults}.ei`).
