# Testing

Tests in Eider are ordinary code next to the code they test. This page covers `test`
blocks, std/testing's assertions and test doubles, test programs with recorded output, and
compile-fail tests, which check that code is *rejected* with the right error.

## `test` blocks

A `test "name" { ... }` block can sit anywhere among a file's items. `scripts/ei run`
ignores them; `scripts/ei test file.ei` compiles the file with a test driver and runs each
block in order:

```eider
type Stack = { items: List[i32] }

fn push(inout s: Stack, x: i32) { s.items.push(x) }

fn pop(inout s: Stack) -> Option[i32] { s.items.pop() }

fn main() uses io {
    let mut s = Stack(List.new())
    push(inout s, 1)
    push(inout s, 2)
    print(pop(inout s))
}

test "pop returns the last value pushed" {
    let mut s = Stack(List.new())
    push(inout s, 1)
    push(inout s, 2)
    assert pop(inout s) == Some(2)
    assert pop(inout s) == Some(1)
}

test "pop on an empty stack is None" {
    let mut s = Stack(List.new())
    assert pop(inout s).is_none(), "an empty stack has nothing to pop"
}
```

```output
Some(2)
```

```text
$ scripts/ei test stack.ei
test pop returns the last value pushed ... ok
test pop on an empty stack is None ... ok

2 tests, 0 failed
```

- `assert cond` and `assert cond, "message"` fail the test with the message (or
  `assertion failed`) and the file and line. The message may be computed
  (`assert n == 4, "expected 4, got {n}"`); it is built only when the assertion fails.
- Any trap fails the test too (an overflow, an index out of bounds, `unwrap` on `None`,
  `panic`), and the other tests still run.
- A test stops at its first failure. `scripts/ei test` exits 1 when any test failed.
- Test blocks have every capability, so they can print, read files or start threads
  without declaring it.
- A file with only tests, or a library module with no `main` at all, can be run:
  `scripts/ei test stack.ei` (and `check stack.ei` type-checks it). Only `build` and `run`
  need a `main`.
- `scripts/ei test` with no file, in a package directory (one with an `eider.toml`), runs the
  `test` blocks of every module and of `tests/*.ei` (not `target/`, `deps/`, `examples/`,
  `bench/`, `scripts/`, `docs/`, hidden directories or nested packages) and ends with one
  summary: `2 files, 3 tests, 0 failed`. A module's tests run once for each file that
  imports it, and each run counts.

## Assertions with a diff: `std/testing`

`testing.assert_eq(got, want)` compares two values (any type with `Eq` and `Show`) and,
when they differ, prints both and where their text first differs before failing:

```eider
import std.testing

fn slugify(title: String) -> String {
    let mut out = String.from("")
    for c in title.bytes() {
        if c >= 65 && c <= 90 {
            out.push_byte(c + 32)
        } else if c == 32 {
            out.push_byte(45)
        } else {
            out.push_byte(c)
        }
    }
    out
}

fn main() uses io {
    print(slugify(String.from("Hello World")))
}

test "slugify" {
    testing.assert_eq(slugify(String.from("Hello World")), String.from("hello-world"))
    testing.assert_eq(slugify(String.from("A B C")), String.from("a-b-c"))
}
```

```output
hello-world
```

If `slugify` forgot the hyphen, the test would report:

```text
test slugify ... FAILED
    assertion failed: values differ
   got: hello world
  want: hello-world
  (first difference at byte 5) (std/testing.ei:65)
```

The message is the two values (`assert_eq` stops the test with `panic` and a computed
message). The location is the line in std/testing that stops the test, not your call (there is
no caller location yet); the test's name and the two values tell you which check failed.
For text with several lines it adds a line diff (`- got`, `+ want`). `assert_ne(got, avoid)`
and `assert_ok(result)` (the value of an `Ok`, or a failure that prints the `Err`) work the
same way.

## Test programs with recorded output

For larger behaviour, a test is a program whose output is compared with a recorded file.
That is how std, the packages and the examples in this repository are tested
(`tests/std/run.sh`, `tests/packages.sh`): `tests/<name>_test.ei` next to
`tests/<name>_test.out`. `testing.suite(name)` collects many checks, reports every
failure (not just the first) on stderr, and gives `main` its exit code:

```eider
import std.testing

fn main() -> i32 uses io {
    let mut t = testing.suite("arithmetic")
    t.eq("addition", 2 + 2, 4)
    t.eq("division rounds toward zero", -7 / 2, -3)
    t.check("remainder sign follows the dividend", -7 % 2 == -1)
    print("checked")
    t.done()
}
```

```output
checked
```

`t.done()` prints `arithmetic: 3 checks, 0 failed` to stderr and returns 0, or 1 when a
check failed. stdout keeps only what the program itself prints, so it can be compared with
a recorded `.out` file.

## Test doubles

Code that talks to the outside world through a trait can be tested without it. std's I/O
goes through the `std/stream` traits `Reader` and `Writer`, and time through the
`time.Clock` trait, and std/testing has deterministic implementations of each:

| Double | Stands in for | What it does |
|---|---|---|
| `testing.fake_clock(mono_ns, wall_ns)` | `time.Clock` | time moves only when the test calls `advance(d)`, or the code under test sleeps on it |
| `testing.script(steps, chunk)`, `testing.chunks(data, n)` | a `Reader` | plays back `Data(bytes)` in reads of at most `chunk` bytes, `Pause` (a deadline read times out), `Fail(kind)`, `End` |
| `testing.sink(n)`, `testing.failing_sink(n, at, kind)` | a `Writer` | takes at most `n` bytes per write, can fail after `at` bytes, counts flushes |
| `testing.pipe()` | both ends of a pipe | in memory; an empty pipe never waits |

A rate limiter that takes its clock as a type parameter, tested on a fake clock:

```eider
import std.time
import std.testing

type Limiter[C] = { clock: C, every_ns: i64, last_ns: i64 }

fn limiter[C: time.Clock](clock: C, every: time.Duration) -> Limiter[C] {
    Limiter(clock, every.as_ns(), -every.as_ns())
}

fn allow[C: time.Clock](inout l: Limiter[C]) -> bool uses clock {
    let now = l.clock.mono_ns()
    if now - l.last_ns < l.every_ns { return false }
    l.last_ns = now
    true
}

fn main() uses io, clock {
    let clock = testing.fake_clock(0, 0)
    let mut l = limiter(clock, time.millis(100))
    print(allow(inout l))
    print(allow(inout l))
    clock.advance(time.millis(99))
    print(allow(inout l))
    clock.advance(time.millis(1))
    print(allow(inout l))
}
```

```output
true
false
false
true
```

Copies of a FakeClock share their time, so the test keeps one copy to advance while the
limiter holds another. In production the same code takes `time.system()`.

A writer that accepts two bytes per call checks that the code under test copes with short
writes:

```eider
import std.stream
import std.testing

fn main() uses io {
    let mut w = testing.sink(2)
    match stream.write_str(inout w, "hello, world") {
        Ok(()) => print(w.text())
        Err(e) => print(e)
    }
}
```

```output
hello, world
```

`tests/std/testing.ei` in the repository tests a small line-protocol service this way:
timeouts in the middle of a line, short reads and writes, and a reset connection.

## Compile-fail tests

Some of the most important properties of a program are things that must *not* compile: a
capability that must be declared, a reference that must not outlive a write. The compiler
runs suites of such files:

```text
checks/
  fail/
    push_while_borrowed.ei
    save_needs_fs.ei
  pass/
    copy_first.ei
```

Each file in `fail/` starts with the error it must produce, as `// expect: CODE LINE:COL`
(the header is line 1 of the file):

```text
// expect: E0308 6:11
fn main() uses io {
    let mut names: List[String] = List.new()
    names.push(String.from("ada"))
    let first = names[0]
    names.push(String.from("grace"))
    print(first)
}
```

Every file in `pass/` must compile. Run the suite with `scripts/ei test --compile-fail
checks`:

```text
compile-fail tests (checks/fail)
  ok   push_while_borrowed.ei       E0308 at 6:11 (fix compiles)
  ok   save_needs_fs.ei             E0201 at 7:11 (fix compiles)

compile-pass tests (checks/pass)
  ok   copy_first.ei

3 passed, 0 failed; error-code coverage 2/54
codes without a compile-fail test: E0001 E0002 ...
```

When the diagnostic carries a fix, the runner applies it and checks that the fixed file
compiles, or fails with a different error: a fix must never lead back to the same error.
A file containing `// mode: test` is checked as a test build (no `main` needed), and
`// mode: wasm` as a WebAssembly module. The last lines count how many of the language's
error codes the suite covers; the repository's own suite, `tests/checks`, covers every
one.

In these docs, a code block marked `eider,compile_fail=E0308` is the same kind of test.

## Failed asserts clean up; skipping a test

An `assert` that fails directly in a test's body reports the failure and then leaves the test **through its
`defer`s and drops**, so what the test set up is torn down (a helper process stopped, a file removed) and the next
test starts clean. In a function the test calls, a failed assert is still a trap that does not unwind (the rule
in [memory](../reference/memory.md)); keep the `defer` in the test and the asserts in its body, or return a value
from the helper and assert on it.

`skip("reason")` ends a test that cannot run here (no KVM, no user namespaces, a missing binary). The test is reported
as `test name ... skipped (reason)` and counted apart: `7 tests, 0 failed, 2 skipped`, so a suite on a machine that
lacks something no longer reports checks that never ran as passed. In the test's own body it returns through the
test's defers; called from a helper it leaves like a trap (no defers), so put it at the start of the test. A
program that has its own function or variable named `skip` keeps it.

```eider,ignore
test "boots a microVM" {
    if !fs.exists(l("/dev/kvm")) { skip("no /dev/kvm") }
    let vm = start_vm()
    defer stop_vm(vm)
    assert vm.booted(), "the guest did not boot"     // a failure still runs stop_vm
}
```

`--strict` (or `EIDER_TEST_STRICT=1`) makes a skip a failure, for CI machines where a missing dependency should be loud.

## Waiting and ports: no fixed sleeps, no fixed ports

A test that sleeps a fixed time to let something happen, or that listens on a port it chose, passes alone and
fails on a busy machine or next to another test. Two rules avoid most of it.

**Wait for the condition, with a generous deadline.** `testing.wait_until(deadline, f)` calls `f` until it
returns true or the deadline passes, and says which. The deadline is how long the test may take when
something is wrong, so make it long (10 seconds or more): a passing test never waits that long.

```eider,ignore
let started = Mutex.new(false)
// ... a task that sets `started` when the server is listening ...
assert testing.wait_until(time.after(time.seconds(10)), || { started.get() }), "the server did not start"
```

When one side of a test has a timeout of its own, give the other side a longer one: a client that waits
5 seconds for a server whose own limit is 5 seconds fails half the time under load.

**Let the system choose the port.** `testing.listen_local(nonblock)` listens on 127.0.0.1 at port 0 and
returns the socket and the port it got. For a server that is another process, `testing.free_port()` gives a
port that was free a moment ago. Do not pick ports from 32768 up by hand: Linux hands those to outgoing
connections, so a fixed port there is sometimes taken.

```eider,ignore
let l = testing.listen_local(false).unwrap()
let url = "http://127.0.0.1:{l.port}/"
```

## Running everything

- `scripts/ei test`: every test of the package in this directory (every file that has a `test` block, each run
  once, one summary); `scripts/ei test dir` does the same for the package in `dir`.
- `scripts/ei test file.ei`: one file's test blocks.
- `scripts/ei test --jobs N` (or `test dir --jobs N`): up to N test files of the package run at once. The
  output is the same as without it, file by file in the order of the files. Each file's run gets a `TMPDIR`
  of its own (`testing.temp_dir` makes its directories there), removed afterwards. A file that fails with
  "address already in use" gets a note: a test that listens on a port it chose collides with another
  file's (see "Waiting and ports" above). `-j N` is something else: the compile jobs of one build.
- `scripts/ei test --compile-fail dir`: a compile-fail suite.
- `sh tests/run.sh`, `sh tests/std/run.sh`, `sh tests/packages.sh`: the repository's run
  tests, std and packages, each comparing output with recorded files.
- `sh scripts/verify.sh`: everything, under gcc, clang, ASan+UBSan and TSan.

Programs built for the sanitizers use `EIDER_CFLAGS`, for example
`EIDER_CACHE=off EIDER_CFLAGS="-fsanitize=thread -g" scripts/ei build prog.ei`.

## Filters, tables, benchmarks and fuzz targets

`eiderc test --filter NAME file.ei` runs only the tests whose name contains `NAME` and counts
the others (`2 tests, 0 failed, 3 filtered out`); `eiderc test` with no file takes the same
options for every file of the package.

`std/testing` has the rest, all of it ordinary `test` blocks:

- `testing.table("clamp", cases, f)` runs `f` on each `(input, expected)` pair, prints every
  failing case with both values, and fails the test once at the end.
- `testing.bench("parse", 10_000, || { parse(req) })` runs once as a smoke test; with
  `eiderc test --bench` it runs the given number of times and prints `bench parse: 10000
  runs, 1520 ns/run` to stderr.
- `testing.fuzz("decode", seed, corpus, |b: List[u8]| { decode(b) })` runs the target on the
  corpus and then on 200 generated inputs (`eiderc test --fuzz N` for N) from a seeded
  generator, so a run is repeatable; a trap in the target is contained, the failing input
  is printed as hex with the seed and case number, and the test fails.
- `testing.temp_dir("name")` and `testing.remove_dir(dir)` make and remove a fixture directory.

A service tests its routes in-process with `http/testing` (eider-http): a client that calls a
router or a middleware stack directly, no port.

## Property tests

A property test states something that holds for every value of a type and lets the library look for a
value that breaks it. `testing.property(name, seed, runs, f)` runs `f` on `runs` generated values; `f`
fails by trapping (an `assert`, a `panic`, an overflow).

```eider,ignore
import std.testing

@[derive(Arbitrary)]
type Order = { id: u64, qty: i32, tags: List[String] }

test "an order survives encoding" {
    testing.property("order round trip", 1, 200, |o: Order| {
        assert decode(encode(o.copy())) == o
    })
}
```

When a value fails, a smaller one that still fails is searched for and printed, so the report shows
`qty=-6` and not the first large random value:

```text
FAIL orders: case 1 of 300 (seed 7)
  counterexample: Order(id=0, qty=-6, tags=0, shape=Rect(101, 0))
  wide and negative (tests/std/property.ei:38)
  (made smaller in 137 steps)
```

- The same seed gives the same values on every machine; change it to try others.
- A type is generated if it implements `testing.Arbitrary`: the integers, `bool`, `String`, `List`,
  `Option`, and any record or enum with `@[derive(Arbitrary)]` whose parts are. It must also be `Show`,
  to be printed.
- For a type with rules of its own (a sorted list, a valid date), write `arbitrary` by hand from
  `g.draw()` and `g.below(n)`, with smaller choices giving simpler values. Shrinking then works for it
  too: it edits the choices and builds the value again, so there is no shrinker to write.

## Coverage

`eiderc test --coverage file.ei` runs the tests and then prints which lines of the file's
package's modules they ran (the code under test: `test` blocks themselves are not counted):

```text
coverage (lines of the package's modules that the tests ran):
  shapes.ei     5/9      55.5%  not run: 12, 14, 19-20
  sub/extra.ei  1/1      100.0%
  total         6/10     60.0%
```

`--lcov FILE` also writes lcov's tracefile format (`SF:`, `DA:<line>,<hits>`, `LF:`, `LH:`),
which `genhtml` and editors read; it implies `--coverage`. With no file, `eiderc test --coverage`
runs the package's files and prints one report over all of them, summing the hits of a line
that several runs reach.

`--coverage-functions` prints that report and, before it, one row per function: where it is
declared, its name, and how many of its lines ran.

```text
coverage by function (lines of each function that the tests ran):
  shapes.ei:3     area          3/3      100.0%
  shapes.ei:10    describe      2/4      50.0%
  shapes.ei:18    never_called  0/2      0.0%  never called
  sub/extra.ei:3  twice         1/1      100.0%
```

A method is `Type.method`. The instances of a generic function are one function, run if any
instance ran. The lines of a closure belong to the function it is written in. A closure written in
a `test` block is in no function: its lines are only in the file's row. The lcov file has the same
functions as `FN:<line>,<name>` and `FNDA:<calls>,<name>` records with `FNF` and `FNH`; where two
functions of a file have one name (a method implemented for `Slot[i32]` and for `Slot[bool]`) the
name gets `@<line>`, because lcov tells a file's functions apart by name.

`--coverage-min PERCENT` is a gate for CI: when the total is below `PERCENT` (a number from 0 to
100 with at most one decimal, compared with the total as printed), the run prints
`eiderc: coverage 60.0% is below the minimum 80.0% (--coverage-min)` to stderr and exits 1, even
if every test passed. With no file the gate is on the package's one report. A run that measured no
line (no test file, or nothing built) is at 0.0%. Both options imply `--coverage`:

```sh
eiderc test --coverage-min 80 --lcov target/coverage.info
```

The compiler adds a counter at the start of each run of statements (a function body, a branch
of an `if` or `match`, a loop body, the statements after either), so a line counts as run when
the segment it is in started; a line a trap or a `return` cut short in the middle of a segment
still counts. The counters are atomic and shared by every thread of the test. A build with
`--coverage` is a different program from one without (it has the counter calls), so it has its
own cache entry; the counts come back through a file the runtime writes when the test process
exits. Lines of code that is never instantiated (a generic function nothing calls) have no code
and are not listed.
