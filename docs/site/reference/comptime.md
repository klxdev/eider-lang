# Compile-time evaluation

A constant whose initializer is marked `comptime` is computed by running ordinary Eider code
while the program is compiled. The result is spliced into the program as a literal, so at
run time the constant costs nothing. Plain constants (see [Items](items.md#constants)) are
limited to literals and folded integer expressions; `comptime` lifts that limit for the
expression, but not for the type.

```text
const_item = ["pub"] "const" name ":" type "=" "comptime" expr
```

```eider
fn fib(n: u64) -> u64 { if n < 2 { n } else { fib(n - 1) + fib(n - 2) } }

fn table_sum() -> i32 {
    let mut xs: List[i32] = List.new()
    for i in 0..10 { xs.push(i * i) }
    let mut s = 0
    for x in xs { s += x }
    s
}

const F20: u64 = comptime fib(20)
const SQUARES: i32 = comptime table_sum()
const LARGE: bool = comptime F20 > 1000

fn main() uses io {
    print(F20)
    print(SQUARES)
    print(LARGE)
}
```

```output
6765
285
true
```

## Types

The constant's type is an integer type, `bool` or `str`, or a value made of those: a record,
a tuple, an array, an enum value (`Option` included), a `String`, a `List` or a `Box`
(see [Structured values](#structured-values)). A float, a `Map`, a function, a `Ref`, a
`Mutex` or a `Chan` is E0807, reported at the constant's name. The expression itself may use
any part of the language that needs no capability: owned data, records, enums, generics,
closures, `match`, `Map`, `Ref`, functions of imported modules ([What runs](#what-runs) lists
the built-in operations and the few that are not run). Negative results are fine.

```eider
const GREETING: str = comptime pick(3)

fn pick(n: i32) -> str {
    if n > 2 { "many" } else { "few" }
}

fn main() uses io { print(GREETING) }
```

```output
many
```

```eider,compile_fail=E0807
const HALF: f64 = comptime 1.0 / 2.0

fn main() {}
```

### Computed text

A `str` constant may be computed as a `String`: the text the expression builds becomes the
constant's literal, so text put together at compile time is a `str` like one written out. It
can be passed where a `str` is expected, matched as a pattern, used in other constants and as
an attribute's value. (This is the one place a `String` becomes a `str`: the text lives in the
program, so nothing can outlive it.)

```eider
fn signature(name: str, cols: List[str]) -> String {
    let mut out = "{name}("
    for i in 0..cols.len() {
        if i > 0 { out.push_str(", ") }
        out.push_str(cols[i])
    }
    out.push_str(")")
    out
}

const USERS: str = comptime signature("users", List["id", "email"])

fn shout(s: str) -> usize { s.len() }

fn main() uses io {
    print(USERS)
    print(shout(USERS))
}
```

```output
users(id, email)
16
```

### Structured values

A comptime constant can hold a whole table: parse a schema, a grammar or a list of routes once,
at build time, and let the program and the other comptime constants read the result.

```eider
type Column = { name: String, nullable: bool }
type Table = { name: str, columns: List[Column] }

fn parse(spec: str) -> Table {
    let mut cols: List[Column] = List.new()
    cols.push(Column(String.from("id"), false))
    cols.push(Column(String.from(spec), true))
    Table("users", cols)
}

const USERS: Table = comptime parse("email")
const WIDTH: usize = comptime USERS.columns.len()

fn main() uses io {
    let t = USERS
    print("{t.name} has {WIDTH} columns; the last is {t.columns[1].name}")
}
```

```output
users has 2 columns; the last is email
```

- **Each use is a new value.** Writing `USERS` gives the program a value of its own:
  changing it never changes the constant or the next use. A record or a String is built
  there (its memory is allocated then), so read it once into a `let` when it is used many
  times, as with an embedded file.
- **A List of plain data is a table.** A constant List whose elements are integers, bools,
  text (`str` or `String` without a NUL byte), tuples, arrays, enum values, records without
  `Drop`, or Lists of these is laid out in the program's data when it is built. A use reads
  it in place: nothing is allocated or copied, `TABLE[i]` and `TABLE.len()` cost what they
  cost on any List, and the table can be passed to functions, stored and read from several
  tasks. It is still a value: a copy that is changed (`let mut t = TABLE` and then
  `t.push(x)`) is copied at that moment, as any List with a second holder is. A List with a
  `Box`, a `Map` or a record with `Drop` in its elements is built at each use, as before (what counts is the value: a list of
  `Option[Box[T]]` that holds only `None` is a table).
- **Another comptime constant can read it** (`WIDTH` above) in any order, so a schema is
  parsed once however many constants are derived from it.
- **Not a pattern.** A structured constant can't be a `match` pattern (E0401); compare with
  `==` in a guard.
- A `List[u8]` whose initializer is exactly `embed("file")` stays the embedded file's bytes
  (below); any other `List[u8]` expression is computed like the rest.

## Embedding a file

`embed("path")` inside a `comptime` initializer is replaced, before the constant is
evaluated, by the text of a file as a string literal. It is the one thing a `comptime`
expression can read from the outside, and it asks for no capability because it is not
evaluated code: the compiler reads the file.

```eider,ignore
const QUERY: str = comptime embed("sql/users.sql")
const QUERY_LINES: usize = comptime count_lines(embed("sql/users.sql"))
```

- The argument is a string literal, the path relative to the directory of the file that
  declares the constant.
- The file must lie inside the declaring package (the directory of its `eider.toml`; for a
  file in no package, the file's own directory), after symlinks are resolved. Absolute paths
  and paths that leave the package are E0807, as are a missing file, a directory, text that
  is not valid UTF-8, and an argument that is not a literal.
- The text is part of the compiled program, so changing the file changes what is built and
  invalidates the build cache for the units that use it. There is no run-time file access.

### Binary data

Declare the constant as `List[u8]` to embed a file of any content (an image, a font, a
database, a compiled page): the type picks the form, and the UTF-8 rule above applies only to
`str`.

```eider,ignore
import std.bytes

const LOGO: List[u8] = comptime embed("web/logo.png")

fn add_logo(inout body: List[u8]) {
    bytes.append(inout body, LOGO)    // each use is the file's bytes as a new list
}
```

- The initializer must be exactly `embed("path")`: nothing else about a `List[u8]` is
  computed at compile time (E0807 otherwise).
- The bytes are in the program's read-only data. A use makes a new list of them (one
  allocation and copy of the file's size), which the program owns: changing it, pushing to it
  or passing it on never changes the constant or the next use. A constant of this kind owns
  no heap memory, so E0504 does not apply to it. Read it once into a `let` when it is used
  many times.
- Everything else is the same as for text: the path rules, the failures at build time, the
  build cache.

### A directory

`embed_dir("dir")` embeds every file under a directory, for a static site or a set of
migrations. The constant is a `List[u8]`: an archive that `std/embed` reads.

```eider,ignore
import std.embed

const WEB: List[u8] = comptime embed_dir("web")

fn page(path: List[u8]) -> Option[List[u8]] {
    embed.get(WEB, path)        // a copy of the whole archive: take it once into a `let` for many lookups
}
```

- The files are the regular files under the directory, recursively, in byte order of their
  paths (relative to the directory, with `/`), so the archive does not depend on the order the
  file system lists them.
- The directory and every file must be inside the package (checked before anything is read). A
  symbolic link to a file is that file; one to a directory, another kind of file, a missing or
  empty directory and a type other than `List[u8]` are E0807.
- `embed.get(archive, path)` is the file's bytes or `None`; `embed.paths` and `embed.assets`
  list them. Reading takes no capability and no file system.

## Generated modules

`import name = comptime expr` imports a module whose source text is computed while the program
is compiled. The expression is a `String`; it is evaluated like a comptime constant, the text
is parsed as a module, and `name.item` then names its `pub` items like those of any import.
This is how a library turns a file into typed code: a record per query of a `.sql` file, a
function per route of a schema.

```text
gen_import = "import" name "=" "comptime" expr
```

```eider
import std.strings
import cfg = comptime settings("port retries")

/// A record with one field per word, and a function that makes one.
fn settings(names: str) -> String {
    let mut fields = String.from("")
    let mut zeros = String.from("")
    for n in strings.split(String.from(names), " ") {
        if fields.len() > 0 {
            fields.push_str(", ")
            zeros.push_str(", ")
        }
        fields.append(n)
        fields.push_str(": i64")
        zeros.push_str("0")
    }
    let mut out = String.from("pub type Settings = {{ ")
    out.append(fields)
    out.push_str(" }}\npub fn empty() -> Settings {{ Settings(")
    out.append(zeros)
    out.push_str(") }}\n")
    out
}

fn main() uses io {
    let mut s: cfg.Settings = cfg.empty()
    s.port = 8080
    print(s.port + s.retries)
}
```

```output
8080
```

The rules:

- **The generator is ordinary code** with the limits of every comptime expression: no
  capabilities, so it reads files only through [`embed`](#embedding-a-file).
- **The module sees the imports of the file that declares it**, and has none of its own (an
  `import` in the text is E0807). A generator that writes `postgres.Conn` works in a file that
  imports `postgres`. It does not see the declaring file's own items.
- **Only the declaring file names it**, from the import on. Its items are private to the pair
  unless marked `pub`; to pass a generated type on, name it in a `pub` item of your own.
- **It is a module like any other afterwards**: its types appear in signatures, its functions
  are checked and compiled once, and its own `comptime` constants are evaluated. Other
  comptime constants may call into it.
- **Errors point into the text.** Text that does not parse is E0807 at the import, with the
  line quoted. An error inside a module that parses is reported in `file.ei#name` at its line
  and column, and the help quotes the line. `eiderc expand <file.ei> --generated` prints the
  whole text of each generated module.

```eider,compile_fail=E0807
import m = comptime String.from("pub fn f( -> i64 {{ 1 }}")

fn main() uses io { print(m.f()) }
```

## How a constant is evaluated

The comptime constants of a program are evaluated before the program is checked. For each
one the compiler checks an *evaluator program*: the whole program without any `main` and
without test blocks, plus a function that returns the expression. That function is then
run by the compiler's interpreter of its typed IR: no C compiler, no linker and no files
are involved, and the interpreter can reach nothing outside the program. Its value replaces
the expression as a literal, so the rest of the program sees an ordinary constant.

What follows from that:

- **No capabilities.** The evaluator declares none, so calling anything that uses `io`,
  `fs`, `clock` or another capability is E0201, with the help "`comptime` evaluation can't
  use capabilities" (and no fix).
- **Any order.** A comptime constant may use plain constants and comptime constants
  declared before or after it, and so may plain constants and functions. A constant that
  needs another one's value is evaluated after it; while constants are still unevaluated,
  the functions and constants that name them are left out of the evaluator. Constants
  that need each other's values (a cycle) are E0110 ("unknown name"), with a help that says
  so.
- **Errors anywhere surface early.** An error elsewhere in the program is found by the
  evaluator and reported as it is.

```eider,compile_fail=E0201
fn noisy() -> i32 uses io {
    print("hi")
    1
}

const N: i32 = comptime noisy()

fn main() {}
```

```eider
const A: i32 = comptime C / 10 - 1
const B: i32 = A * 2

fn scaled() -> i32 { B + C }

fn main() uses io {
    print(A)
    print(scaled())
}

const C: i32 = comptime 3 * 10
```

```output
2
34
```

```eider,compile_fail=E0110
const A: i32 = comptime B + 1
const B: i32 = comptime A * 2

fn main() {}
```

## What runs

The interpreter runs every statement of the language on integers, `bool`, text and the values
made of them, and gives what the built program would give: the same values, the same traps
with the same messages. The built-in operations are listed here; the ones that are not run
stop the evaluation with E0807, "comptime evaluation can't ...", and the message of a
built-in names it and the file and line of the call (``comptime evaluation can't run `Task.catch` (app.ei:12)``).

| Built-in | At compile time |
|---|---|
| integer arithmetic (checked and wrapping), bitwise operators, shifts, comparisons, `as`, a range type's `try_from` | yes, with the run-time traps |
| text: `String.from`, `String.from_int`, `String.from_bytes`, `len`, `is_empty`, `push_str`, `append`, `push_byte`, `byte`, `slice`, `bytes`, interpolation with the format specs of integers and text, `str` patterns | yes |
| `List`: `List.new`, `push`, `pop`, `clear`, `contains`, `sum`, `len`, `is_empty`, indexing | yes |
| `List`: `insert`, `remove`, `truncate`, `extend`, `swap`, `remove_range`, `slice`, `List.filled` | yes, since 0.10.3 (`index out of bounds` and `slice out of bounds` as at run time; `List.filled` counts one statement per element toward the limit below) |
| `Map`: `Map.new`, `insert`, `get`, `contains`, `remove`, `keys`, `values`, `entries`, `len`, `is_empty` | yes; the order of a `Map.new()` is unspecified, at compile time as at run time |
| `Map.deterministic()` | yes, since 0.10.3: the keys are hashed as the runtime hashes them, so the order is the built program's |
| `Box.new`, `Ref` (`new`, `get`, `set`, `read`, `update`), `Mutex` (`new`, `get`, `set`, `update`, `modify`), `Chan` (`new`, `send`, `recv`, `try_recv`, `recv_timeout`, `close`) | yes, on the one thread there is: a `recv` that would wait stops the evaluation |
| `==`, `<`, `compare`, `hash`, `to_string`, `show`, `copy`, `Default`, derived or your own | yes |
| `panic`, `assert`, `unwrap` | yes: the trap is the constant's E0807 |
| `skip(reason)` | yes, since 0.10.3: outside a test it is the runtime's trap, `skip() outside a test` |
| core/sys's buffer helpers (`sys.lit`, `sys.to_string`, `sys.send`, `sys.send_all`, `sys.take`) | yes (the ones that pass a whole `List[u8]` again since 0.10.3) |
| floats: an `f32` or `f64` value, float arithmetic, float formatting (`"{x}"`, `"{x:.2}"`, `to_string`) | no: the interpreter computes with integers and has no float values, so a function that has one is not run, and neither is a float literal. Formatting alone could be matched digit for digit (the runtime's is exact integer code), but there is no float to format |
| `Task.catch` | no: what it contains is not the same on every platform (a WebAssembly module can't contain a trap), and a contained trap abandons its frames without unwinding, which the interpreter does not model |
| `spawn`, `Task.join` | no: there are no threads at compile time, and what threads compute can depend on their schedule |
| `now_ms()`, `print`, files, the network, the environment | no: they need a capability (E0201 before the evaluation starts) |
| a `dyn` value | no: the interpreter has no dynamic dispatch (it is not a built-in; unchanged in 0.10.3) |
| a record with its own `Drop` | no: `Drop` doesn't run at compile time |
| `assert` and `skip` in a test block's own body | never reached: the evaluator has no test blocks |
| other `extern "c"` functions (std/math's, the core's files and processes) | no: the interpreter runs no C |

```eider
fn window(xs: List[i32]) -> List[i32] {
    let mut w = xs.slice(1, xs.len())
    w.insert(0, 0)
    w.swap(0, w.len() - 1)
    w.extend(List.filled(7, 2))
    w
}

const W: List[i32] = comptime window(List[1, 2, 3, 4])

fn main() uses io { print(W) }
```

```output
[4, 2, 3, 0, 7, 7]
```

## Traps and failures

If the evaluation traps (overflow, a bounds check, division by zero, `panic`, a failed
`assert`, `unwrap` of `None`), the constant is E0807 "comptime evaluation of `N` failed:"
followed by the message the built program would print; the file is named `program` when
the trap is in the file being evaluated:

```eider,compile_fail=E0807
fn check(n: i32) -> i32 {
    if n > 3 { panic("too big") }
    n
}

const N: i32 = comptime check(5)

fn main() {}
```

(The message is "comptime evaluation of `N` failed: eider: runtime error: too big
(program:2)".) A literal that doesn't fit the constant's type, or a constant expression
that overflows while it is folded, is reported before evaluation, as for a plain constant
(E0501).

Calls nest at most 1,000 deep during evaluation; deeper recursion is the runtime's stack
overflow message ("eider: runtime error: stack overflow (program:0)"). An evaluation that
runs more than a billion IR statements stops with E0807 too. A value of a type with its own
`Drop` can't be made during evaluation (`Drop` doesn't run at compile time), and neither can
threads.

When a constant fails, the program's other comptime constants are still evaluated and
every error is reported; uses of the failed constant report nothing more. A comptime constant
whose evaluation runs a function that uses the failed one (or reads it itself) is not
evaluated: it fails with it, without a diagnostic of its own, whatever the failed constant's
type is.

## Cost

Each comptime constant costs one check of the program and an interpretation of its
expression: tens of microseconds for most constants (`tests/run/comptime.ei`'s four
constants check in about 10 ms, against 0.6 s when every constant was built with the C
compiler). Comptime evaluation needs no C compiler, so `eiderc check` works without one.

Generic code can also look at a type's fields, variants and attributes while it is
specialized: see [Comptime reflection](reflection.md). Reflective code called by a comptime
constant is evaluated like any other.
