# Capabilities

A function that has an effect on the world outside the program (printing, reading files,
the network, the clock, starting threads, calling C) says so in its signature with a
`uses` clause. The compiler checks that every function declares the capabilities of
everything it calls, so the signature of a function tells what it can do, and a dependency
can't do more than its importer allows.

```eider
fn greet(name: str) uses io {
    print(name)
}

fn main() uses io {
    greet("eider")
}
```

```output
eider
```

## The capabilities

| Capability | Covers |
|---|---|
| `io` | standard input, output and error (`print`, std/io), program arguments, the environment, exiting (std/env) |
| `fs` | the file system (std/fs) |
| `net` | sockets and DNS (std/net) |
| `clock` | the clock and sleeping (`now_ms()`, std/time) |
| `threads` | starting threads (`spawn`) |
| `ffi` | calling C (`extern "c"` functions); see [C interop](ffi.md) |
| `sysadmin` | changing how the operating system itself is set up: namespaces, network interfaces, addresses and routes (std/namespace, std/tun, std/netlink; Linux). Separate from `net`, which only talks over the network that is there |
| `python`, `js`, `wasm` | reserved for interop with those runtimes; accepted in `uses`, but nothing in the toolchain uses them yet |

Running another program (std/proc, std/child) needs `io, fs, net`, since the child can do
anything. Functions that compute without effects (std/bytes, std/strings, std/sort, the
collections) need nothing.

A name in `uses` that isn't one of these is E0203, which lists the known ones.

## The `uses` clause

```text
fn_signature = "fn" name [generics] "(" params ")" ["->" type] ["uses" cap {"," cap}]
```

`uses` comes after the result type, before the body, and lists capabilities separated by
commas (a repeated one is harmless). It may start on the next line. It belongs to
functions only: methods in an `impl` have it too, trait method declarations may have it,
and there is no file-level or module-level `uses`.

## The rule

A call needs, in the calling function's `uses`, every capability the callee declares
(E0201 "call to `f` requires capability `fs`"). The same holds for:

- the built-ins: `print` needs `io`, `now_ms` needs `clock`, `spawn` needs `threads`;
- methods and associated functions (`log.write()` with `fn write(self) uses fs`);
- using a function as a value (`let f: fn() = hello` needs `hello`'s capabilities where the
  value is made);
- a call written inside a closure: the closure's body is checked with the capabilities of
  the function it is written in.

So capabilities propagate up the call graph to `main`, which declares everything the
program does. E0201 comes with a machine-applicable fix that adds the capability to the
enclosing function's `uses`; applying it moves the error up one level, to that function's
callers.

```eider,compile_fail=E0201
fn save() uses fs {}

fn main() uses io {
    save()
}
```

## Function types and capability parameters

A fn type may list the capabilities calling it needs, after its result type, joined with
`+` (a comma would end the parameter or type argument):

```text
fn_type = "fn" "(" [types] ")" ["->" type] ["uses" cap {"+" cap}]
generic = name [":" bounds] | "uses" name
```

```eider
fn run(f: fn() uses io) uses io {
    f()
}

fn main() uses io, clock {
    run(|| print("hi"))
    let g: fn(i32) -> i32 uses io + clock = |x| -> i32 {
        print(x)
        x + 1
    }
    print(g(1))
}
```

```output
hi
1
2
```

- **Calling a fn value needs the capabilities of its type** (E0201 "call to `f`"). A closure's
  type carries exactly the capabilities its body uses (`|| print(1)` is `fn() uses io`); a
  named function used as a value carries its own `uses`.
- **A value fits a type that lists at least its capabilities** (`fn() uses io` where
  `fn() uses io + fs` is wanted); otherwise E0401, with a help naming the extra capability.
- **A fn type without `uses` is unchecked**, as before: closures of any capabilities fit it
  and calling it needs nothing, because the capabilities were checked where the closure was
  made (a closure is still checked with the capabilities of the function it is written in).
  Existing code, and std's `map`, `sort_by` and the rest, keep working unchanged. The one
  thing a plain fn *parameter* adds is that **its argument's capabilities flow to the
  caller**: passing a `fn() uses io` for `f: fn()` needs `io` where the call is made,
  because the callee will call it without a check.
- In a function's result type a `uses` after a fn type belongs to the function
  (`fn make() -> fn() uses io` declares a function that uses `io`), so a result type that
  carries capabilities is written through a type alias.

### Capability parameters

A generic function can be polymorphic over capabilities with a `uses E` parameter among its
generic parameters, naming it in the fn types of its parameters and in its own `uses`:

```eider
fn map_all[T, U, uses E](xs: List[T], f: fn(T) -> U uses E) -> List[U] uses E {
    let mut out: List[U] = List.new()
    for x in xs { out.push(f(x)) }
    out
}

fn pure_double(x: i32) -> i32 { x * 2 }

fn nums() -> List[i32] {
    let mut l: List[i32] = List.new()
    l.push(1)
    l.push(2)
    l
}

fn main() uses io {
    // E is empty: nothing is needed to call it, so this could be in a function without `uses`
    print(map_all(nums(), pure_double).len())
    // E is io: the call needs io
    let shown = map_all(nums(), |x: i32| -> i32 {
        print(x)
        x
    })
    print(shown.len())
}
```

```output
2
1
2
2
```

`E` is inferred at each call as the union of the capabilities of the arguments that name it
in their fn types, and stands for them in the callee's `uses`; a call that infers nothing
gets the empty set. Like a type parameter, `E` is part of the instance: `map_all` is
compiled once for each set it is called with, and each instance's body is checked with its
set, so a callback that needs more than `E` offers is reported in the body as E0201.

```eider,compile_fail=E0201
fn each[uses E](f: fn() uses E) uses E {
    f()
}

fn run(f: fn() uses io) {
    each(f)
}

fn main() {}
```

## Capabilities of a type parameter's implementation

A generic function over a trait calls whatever implementation its type parameter stands for,
and implementations differ: one reader is a buffer in memory, another prints, a third reads
the clock for a deadline. An implementation may declare more capabilities than the trait's
method does, or fewer. A declaration says "what this implementation needs" by naming the type
parameter in its `uses`:

- `uses R.read`: the capabilities of the method `read` in `R`'s implementation of its bounds;
- `uses R`: those of every method of those implementations;
- `uses Self.read` and `uses Self`, in a trait's default method: the same for the implementing type.

```eider
trait Reader {
    fn read(inout self) -> i64
    fn twice(inout self) -> i64 uses Self.read { self.read() + self.read() }
}

type Memory = { n: i64 }
type Console = { n: i64 }

impl Reader for Memory {
    fn read(inout self) -> i64 { self.n }
}

impl Reader for Console {
    fn read(inout self) -> i64 uses io {
        print("reading")
        self.n
    }
}

fn drain[R: Reader](inout r: R) -> i64 uses R.read { r.read() + r.twice() }

fn quiet() -> i64 {
    let mut m = Memory(2)
    drain(inout m)          // needs nothing: Memory's `read` needs nothing
}

fn main() uses io {
    let mut c = Console(1)
    print(drain(inout c))   // needs io: Console's `read` does
    print(quiet())
}
```

```output
reading
reading
reading
3
6
```

The name is expanded for each instance, like a capability parameter: `drain` with a `Memory`
needs nothing, and with a `Console` needs `io`, at the call and inside its body. A type
parameter without a bound, or a method name no bounding trait has, is E0203. For a `dyn Trait`
argument the name stands for what the trait's declarations list. A method with type
parameters of its own contributes nothing: declare what it needs directly.

A trait method's implementation may declare capabilities its trait declaration doesn't;
the capabilities are checked at each call with the concrete type (see
[Traits](traits.md)). A `Drop` or `From` implementation can't declare any (E0606, E0602),
since those run wherever the language calls them.

## Tests, `main` and `comptime`

- `main` declares its capabilities like any function (`fn main() uses io, fs`).
- A `test` block is checked with every capability, so a test may call anything.
- A `comptime` initializer has none: the help of its E0201 says "`comptime` evaluation
  can't use capabilities" (see [Compile-time evaluation](comptime.md)).

## `ffi` stays inside its package

`ffi` is special in one way: it describes code, not an effect, so it propagates only
inside a package.

- Calling an `extern "c"` function needs `ffi` in the caller's `uses` (and an `unsafe`
  block, E0802; see [C interop](ffi.md)).
- Inside one package, `ffi` propagates like any capability: a wrapper declared
  `uses ffi` asks its callers in the same package for it. The files of a program that are
  in no package count as one package.
- Across a package boundary it doesn't: calling a function of another package needs the
  callee's capabilities except `ffi`. A package's `ffi` is instead granted to it by the
  packages that depend on it (below). The real capabilities still cross: core's wrapper
  around reading a file declares `uses ffi, fs`, so its callers in other packages need `fs`.

So a program calls std and core with `uses io`, `uses fs`, ..., never `uses ffi`:

```eider
import std.fs

fn main() uses io, fs {
    print(fs.exists("no-such-file".bytes()))
}
```

```output
false
```

## Grants to packages

Every package a program depends on is held to the capabilities its importer grants it. In
the importing package's `eider.toml`, each dependency's table lists what it may use:

```toml
[deps.json]
path = "../json"

[deps.store]
git = "https://example.com/store.git"
version = "1.2.0"
uses = ["fs"]
```

A dependency's *capability use* is computed by the compiler from the modules the program
loads from it: every capability named in a `uses` clause of one of its functions (test
blocks excluded), plus `ffi` when it has unmanaged code: an `extern` function, an
`unsafe fn` or an `unsafe` block. Each capability it uses must be in its grant (absent
`uses`: nothing granted), else E0204 at the import:

```text
error[E0204]: package `fsdep` uses capability `fs` in `save` (fsdep.ei:5) but is only granted []
  --> app/main.ei:2:1
  help: to allow it, run `eider grant fsdep fs` in <dir> (it adds "fs" to `uses` in [deps.fsdep] of its eider.toml)
```

- Grants are per dependency edge: a dependency's own dependencies are held to the grants
  in its own `eider.toml`.
- The entry file's package is granted everything; `core` and `std` are the toolchain's and
  need no grant (core is the one package the toolchain grants `ffi`; std has no unmanaged
  code).
- A file in no package can import packages only by path, and isn't held to grants.

The cases are in `compiler/tests/pkgs` (`grants_ok`, `grants_fs`, `grants_chain`) and
`tests/checks/fail/e0204_*`. Packages and `eider.toml` are described in
[Modules and packages](modules.md).

## The runtime sandbox (opt-in)

The rule above is checked when a program is compiled, and it sees Eider code only. A program
built with `--sandbox` also asks the operating system to hold it to the capabilities its
`main` declares, so that a bug in C code it links cannot reach further:

```text
$ eiderc build --sandbox app.ei -o app
$ ./app
eider: runtime error: sandbox: system call socket needs capability `net`, which `main` does not declare
```

- Linux on x86-64 and AArch64 (seccomp, and Landlock where the kernel has it). On other
  systems the flag is accepted and nothing is applied.
- Enforced: `fs` (the file system), `net` (sockets), starting other programs (`io`, `fs` and
  `net` together) and `sysadmin`. Not enforced: `io`, `clock` and `threads`, which the
  runtime itself needs in every program.
- A program with `ffi` code of its own, or one that can start other programs, is confined
  more coarsely.
- `sandbox = true` under `[package]` in `eider.toml` turns it on for the package's programs;
  `--no-sandbox` overrides it. Not for `eiderc test`, libraries or WebAssembly.
- At run time `EIDER_SANDBOX=off` turns it off, `EIDER_SANDBOX=strict` refuses to start when
  the kernel cannot apply all of it, and `EIDER_SANDBOX=report` prints what was applied.

It is a second check behind the compiler's, not a replacement, and it does not separate the
parts of one program from each other. The exact mapping and the limits are in
`docs/design/runtime-sandbox.md` of the compiler's repository.

## `eiderc caps`

`eiderc caps <file.ei>` loads a program as `check` does and prints one JSON line per
(package, capability), at its first use:

```json
{"package":"files","dir":"/src/files","cap":"fs","kind":"uses","fn":"here","file":"files.ei","line":14,"col":10}
```

`kind` is `uses`, `extern` or `unsafe`; `fn` is `name` or `Type.name`; `file` is relative
to the package's directory (a file in no package has `"package":""`). eider-pkg runs it to
check grants when it adds or fetches a dependency.
