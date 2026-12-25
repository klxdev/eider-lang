# The unsafe contract

`unsafe` is where Eider's memory-safety claim stops. A program in the safe subset (no `unsafe`, no package
granted `ffi`) cannot read or write out of bounds, use freed memory, or race; code inside `unsafe` and the C it
calls are outside that claim ([the claim](../../design/memory-safety.md)). This page says what an `unsafe` block, an
`unsafe fn` and an `extern "c"` declaration promise, what the compiler checks for you, and what the runtime guards
at run time, so that the promise can be reviewed.

## What you promise

An `unsafe { ... }` block, or the call of an `unsafe fn`, asserts, for every C function it calls and for every way
the surrounding code can reach it:

1. **The declaration is the C signature.** The `extern "c"` declaration has the types, the argument count and the
   result of the C function it binds, as the C compiler sees them (`i32` is `int32_t`, `usize` is `size_t`, `str` is
   `const char *`). Eider cannot see the C header: a declaration that disagrees with it is undefined behaviour.
2. **The function is memory-safe for these arguments.** Whatever the Eider program can pass (every `i32`, every `str`,
   every byte list of every length), the function reads and writes only memory it owns or was given. If it is not
   safe for some arguments, the safe wrapper around the `unsafe` block checks them first.
3. **`str` is read, not kept.** A `str` argument is a NUL-terminated pointer valid for the call. C must not keep it
   after it returns, and must not write through it (it is `const char *`).
4. **A byte list is a pointer and a length.** C may read `n` bytes at the pointer, and for an `inout List[u8]`
   write them (and no more than `n`). It must not keep the pointer: the list may move, be shared, or be dropped
   after the call.
5. **C calls back only through an `export fn`, and does not unwind or longjmp into Eider.** C may call the program's
   `eider_<name>` functions while the program runs, with arguments of the declared types (a `str` is NUL-terminated
   UTF-8, valid for as long as the callback uses it). It must not write memory it was lent and that Eider has
   taken back, nor `longjmp` over a callback's frames. C that calls `exit`, `abort` or `longjmp` out of the call ends
   or corrupts the program, and C++ exceptions must not escape, from the call or through a callback. The runtime keeps
   its side: a trap in a callback never jumps over C's frames, and a callback returns on the thread it was called on.
6. **C does not touch Eider's state.** It must not install signal handlers, change the runtime's file descriptors or
   threads, or call the runtime's own `ei_*` and `ec_*` functions, except where the package is the toolchain's own
   core.
7. **Threads.** A C function that is not thread-safe is called from one thread at a time. Eider tasks run on
   worker threads, so a C library with global state needs a `Mutex` around its calls (or only one task that calls it).
8. **The resource is released once.** A handle the C library gives out is closed by exactly one holder: see
   [Owning a C resource](#owning-a-c-resource).
9. **An `unsafe fn` says so for its callers.** If the safety of calling an `unsafe fn` depends on its arguments, the
   function says what they must satisfy in its doc comment, and every call site restates why it holds.

Keep `unsafe` blocks small and put a safe function around each: the contract is then a property of one function
that can be read in one place, not of every caller.

## What the compiler checks

| Rule | Error |
|---|---|
| Every parameter and the result of an extern is C-safe: an integer, `f32`, `f64`, `bool`, `str`, `()` as a result, or a `List[u8]` (plain or `inout`) as a parameter. A `String`, a record, an `Option`, a tuple, a function, a `Box`, a value with its own `Drop`, or an `inout` scalar is not | E0803 |
| Calling an extern or an `unsafe fn` needs an `unsafe` block or an `unsafe fn` around the call | E0802 |
| The function that calls it declares `uses ffi` | E0201 |
| A package with externs, `unsafe fn`s or `unsafe` blocks is granted `ffi` by every package that depends on it, in `eider.toml` | E0204 |
| An extern is not a function value (it would escape `unsafe`), and its name is one symbol in the whole program | E0107 and the checker |
| A package with an `[ffi]` table binds only the symbols it lists | E0814 |
| `unsafe` is lexical: it covers the calls written inside the block (closures in it included) and not the code they call | E0802 |

What it does **not** check: that the signature matches the C header, that C is safe, that C keeps no pointer, that
a library is linked in the right version, that two threads do not call C at once.

### The `[ffi]` table

A package says in `eider.toml` which C symbols its externs may bind and which libraries it links:

```toml
[ffi]
symbols = ["deflate", "deflateInit_", "deflateEnd"]   # the C symbols the package's externs may bind
libs = ["z"]                                          # linked as -lz whenever the package is in a build
```

The table is the package's declaration of the unmanaged code it contains, kept apart from the code: a reviewer
reads the list, and a new extern is an error until the list names it (`E0814: extern function `inflate` binds a C
symbol that package `zlib_binding` does not declare in the `[ffi]` table`), so the C surface of a package cannot grow
unnoticed in a change that only touches `.ei` files. The libraries it links are those it names, not whatever a
build command remembered to pass with `-l`. `eiderc caps` reports every extern as part of the package's `ffi` use,
and `eider grant` records who allows it.

A package with externs and no `[ffi]` table still builds, as before: `eiderc lint` reports each extern with the
`undeclared_ffi` lint (group `caps`, level `warn`), so the table can be added when convenient, or the level raised
to `deny` in `[lints]` to make it required for a project. The toolchain's own packages (`core`, `std`) are not held
to the table.

## What the runtime guards

- **A linear overrun of an `inout List[u8]` is caught.** For an `inout` byte list passed to an extern of a package
  other than `core` or `std`, the compiler makes sure the buffer has 64 spare bytes after its length, fills them with
  a known pattern, and checks the pattern when the call returns. If C changed it, the program traps with ``C function
  `name` wrote past the end of its buffer`` and the line of the call (a `Task.catch` can contain the trap) instead of
  going on with a corrupted heap. This is the `ei_ffi_guard_*` canary (`tests/safety/ffi`).
- **A trap does not unwind.** A failed bound or an overflow in Eider code ends the process (or the contained task):
  no drops run, so a C resource held by a value is released by the kernel at exit, not by its `Drop`.

The guard is a detector, not a fence: it does not see a read past the end, a store that skips the pattern, a write
beyond the 64 spare bytes, a write through a pointer C kept from an earlier call, or what C does to memory it
allocated itself. Those are part of the promise above ([memory-safety.md](../../design/memory-safety.md), S12).

## Owning a C resource

A C handle (a file descriptor, a `FILE *`, a library context) that an Eider value holds should be released exactly
once, on every way out of the scope that owns it, and not used afterwards. Eider's `Drop` gives that for a record: a
record with its own `Drop` runs `drop` once, when its last holder goes (the end of its scope, an early `return`, `?`,
`break`, an overwrite), and copies made by binding or passing are the same value, not a second one. So a handle type
is a record with a `Drop`. (`.copy()` and a write to a shared one do make a second value, which `drop` runs for too:
[D6](ownership.md#d6-a-types-own-drop). A handle that users copy keeps the record with the `Drop` in a `Mutex` its
copies share, as `fd.Owned` and `atomic.Atomic` do, with a `Copy` that returns the same handle.)

```eider
import std.fd
import std.fs

fn first_line(path: List[u8]) -> Result[List[u8], String] uses io, fs {
    let f = fd.open_owned(path, fd.READ, 0)?     // an `fd.Owned`
    let data = fd.read(f.raw(), 4096)?           // `?` leaves: `f` is closed on the way out
    Ok(data)                                     // and here too
}

fn main() {}
```

`std/fd` has this for descriptors: `fd.Owned` (made by `fd.open_owned` or `fd.own(n)`, read with `raw()`) closes the
descriptor once, when its last holder goes. It cannot be handed to C (a record with a `Drop` is not C-safe, E0803),
it has no `Default` (a resource is not made from nothing, E0601), it cannot be closed twice (there is no `close` to
call: `Drop` is the only way) and a copy of it, also one made with `.copy()`, is the same descriptor, not another. What it does not give: use after
close of the *number* you took with `raw()` (do not keep it past the `Owned`), and release on a trap (no drops run).

A package writes such a type for its own C library the same way (since 0.10.2; decision C949): `drop` may declare
`uses ffi`, and only that, so it can call the library's release function.

```eider,ignore
extern "c" fn lib_open() -> i32
extern "c" fn lib_close(h: i32) -> i32

pub type Session = { h: i32 }

impl Drop for Session {
    fn drop(inout self) uses ffi {
        if self.h >= 0 { let r = unsafe { lib_close(self.h) } }
    }
}

pub fn open() -> Session uses ffi { Session(unsafe { lib_open() }) }
```

The code that holds a `Session`, in the package or outside it, needs neither `ffi` nor `unsafe` for the value to
go: a drop asks nothing of the place where it runs. That is sound for `ffi` because `ffi` is a property of the
package, not of a call chain: whoever depends on the package grants it `ffi` as a whole, and that grant covers its
`Drop`. No other capability is allowed on `drop` (E0606): `io`, `fs`, `net` and the rest are authority the caller
must have declared, and a drop has no caller.
