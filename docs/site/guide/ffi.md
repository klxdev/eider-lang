# Calling C, and calling Eider from C

Eider compiles to native code through LLVM IR and links with C, so it can call C functions directly and be called from C and C++.
Both directions are deliberately narrow: integers, floats, `bool` and strings cross (and
byte lists, to C, as a pointer and a length), no pointers reach Eider code, and every call
into C is marked so that unmanaged code is always visible, in the source and in the package
graph. [The unsafe contract](../reference/unsafe-contract.md) says what an `unsafe` block
promises and what the compiler and the runtime check around it.

## Calling C: `extern "c"`

Declare the C function with its signature, without a body:

```eider
extern "c" fn abs(n: i32) -> i32
extern "c" fn strlen(s: str) -> usize
extern "c" fn atoi(s: str) -> i32

fn main() uses io, ffi {
    let a = unsafe { abs(-42) }
    let n = unsafe { strlen("eider") }
    let v = unsafe { atoi("1234") }
    print(a)
    print(n)
    print(v + 1)
}
```

```output
42
5
1235
```

Three things make a call to C:

1. **The declaration** names the C symbol. Parameters and the result must be C-safe: an
   integer type (`i32` is `int32_t`, `u64` is `uint64_t`, `usize` is `size_t`, ...),
   `f32` (`float`), `f64` (`double`), `bool`, or `str` (a `const char *` to NUL-terminated text);
   the result may also be `()`. Records of floats cross by value as C structs do (SSE registers
   on x86-64, FP registers for up to four floats or doubles on AArch64). A parameter may
   also be a `List[u8]` (plain or `inout`): C gets a pointer to the bytes and the length, as two
   parameters (see [Limits](#limits)).
   Anything else (a `String`, another List, a record, an `inout` scalar) is E0803.
2. **`uses ffi`** on the function that makes the call (E0201 without it).
3. **An `unsafe` block** (or an `unsafe fn`) around the call (E0802 without it):

```eider,compile_fail=E0802
extern "c" fn abs(n: i32) -> i32

fn main() uses io, ffi {
    print(abs(-1))
}
```

`unsafe` is the programmer's promise that the C function is memory-safe for these
arguments; the compiler can't check C. Keep unsafe code small by wrapping it in a function
with an ordinary, safe signature:

```eider
extern "c" fn toupper(c: i32) -> i32

/// ASCII upper case, through the C library.
fn upper(c: u8) -> u8 uses ffi {
    unsafe { toupper(c as i32) as u8 }
}

fn shout(s: String) -> String uses ffi {
    let mut out = String.from("")
    for c in s.bytes() { out.push_byte(upper(c)) }
    out
}

fn main() uses io, ffi {
    print(shout(String.from("quiet please")))
}
```

```output
QUIET PLEASE
```

An `unsafe fn` is a function whose body may call C and whose callers must themselves use
`unsafe`; prefer a safe wrapper like `upper` above.

### `ffi` and packages

Inside a package, `ffi` propagates like any capability: `shout` needs it because `upper`
does. **Across a package boundary it doesn't**: callers in other packages declare only the
real capabilities a wrapper reaches (`fs`, `io`, ...). Instead, a package with `extern`
functions, `unsafe fn`s or `unsafe` blocks must be granted `ffi` by every package that
depends on it, in `eider.toml` ([Capabilities](capabilities.md#ffi-unmanaged-code-stays-in-its-package)):

```toml
[deps.zlib_binding]
path = "../zlib_binding"
uses = ["ffi"]
```

That is how the toolchain itself is built: the files of `core/` (`sys.ei`, `os.ei`, `libm.ei`,
`crypto.ei`, `prof.ei`) are the only Eider files in the repository with `extern`
declarations, and they bind only the small C core (`core/eider_core.c`, one OS call per
function), libm and the crypto provider. Everything above, std included, is checked Eider.

### Declaring what a package binds: the `[ffi]` table

A package that binds C lists the symbols and libraries in its `eider.toml`:

```toml
[ffi]
symbols = ["deflate", "deflateInit_", "deflateEnd"]
libs = ["z"]
```

`symbols` are the C symbols its `extern "c"` functions may bind: an extern that names another is E0814, so
the C surface of a package changes only where a reviewer sees it. `libs` are linked as `-l<name>` whenever the
package is part of a build, so a user of the package does not repeat them on the command line. Without the
table the package builds as before and `eiderc lint` suggests it (`undeclared_ffi`). See [the unsafe
contract](../reference/unsafe-contract.md#the-ffi-table).

### Linking a C library

C functions outside the C library need their library linked: a package's `[ffi] libs` (above), or
`-l <name>` (repeatable), which passes `-l<name>` to the C compiler for `build`, `run`, `test` and
`build --lib`. Extra flags (include or library directories) go in `EIDER_CFLAGS`:

```sh
EIDER_CFLAGS="-L/opt/foo/lib" scripts/ei run app.ei -l foo
```

### Limits

- Pointers, structs and callbacks do not cross into C from Eider. The one buffer that does is a
  `List[u8]` parameter, plain or `inout`, which C receives as a pointer and a length (`const uint8_t *p,
  uint64_t n`; `uint8_t *p, uint64_t n` for `inout`); an `inout` list is made the caller's own first, and a
  linear overrun of up to 64 bytes past its end is caught when the call returns. A C API that needs a
  struct or a callback is wrapped in a small C function first.
- An extern can't be used as a function value (it would escape `unsafe`). C code calls the program back
  by name, through an [`export fn`](#calling-back-into-a-program).
- Extern functions are global names, not namespaced by module: two declarations of one
  symbol in a program are E0107, even in different modules.
- Extern declarations use an ELF assembler label for the symbol; Mach-O (macOS) would need
  a prefix and isn't supported yet.

## Calling Eider from C and C++: `export fn`

Mark the functions a C program may call with `export`, and build a library:

```eider,ignore
// temps.ei
type Reading = { celsius: i32, sensor: u32 }

export fn to_fahrenheit(c: i32) -> i32 { c * 9 / 5 + 32 }

export fn warmer(a: Reading, b: Reading) -> u32 {
    if a.celsius >= b.celsius { a.sensor } else { b.sensor }
}

export fn is_freezing(c: i32) -> bool { c <= 0 }

export fn unit() -> str { "Fahrenheit" }
```

```sh
scripts/ei build --lib temps.ei -o temps
```

```text
built libtemps.a, libtemps.so, temps.h
```

(The block is marked `ignore` because a library has no `main` to run; the docs' tests run
programs.) The header declares each export as `eider_<name>`, with records of C-safe fields
as structs:

```c
/* generated by eider: C interface */
#ifndef EIDER_TEMPS_H
#define EIDER_TEMPS_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct R_Reading R_Reading;
struct R_Reading { int32_t f_celsius; uint32_t f_sensor; };
int32_t eider_to_fahrenheit(int32_t c);
uint32_t eider_warmer(R_Reading a, R_Reading b);
bool eider_is_freezing(int32_t c);
const char* eider_unit(void);
#ifdef __cplusplus
}
#endif
#endif
```

A C program links either library; both carry the Eider runtime and the C core, so nothing
else is needed:

```c
#include <stdio.h>
#include "temps.h"

int main(void) {
    printf("%d %s\n", eider_to_fahrenheit(100), eider_unit());
    R_Reading a = { 21, 1 }, b = { 25, 2 };
    printf("warmer: sensor %u\n", eider_warmer(a, b));
    printf("freezing: %d\n", eider_is_freezing(-3));
    return 0;
}
```

```sh
cc -std=c11 -o app app.c libtemps.a              # static
cc -std=c11 -o app app.c -L. -ltemps             # shared (LD_LIBRARY_PATH=. ./app)
```

```text
212 Fahrenheit
warmer: sensor 2
freezing: 1
```

The header is valid C++ too (`extern "C"`), so C++ code includes it the same way.

Rules and behaviour:

- Exported functions take and return C-safe types, and records made only of C-safe
  fields (E0803 otherwise); they can't be generic (E0805). A library needs no `main` but
  at least one `export fn` (E0805). `scripts/ei check --lib file.ei` checks one without
  building, `scripts/ei emit-header file.ei` prints the header.
- A trap inside the library (an overflow, a failed bound) ends the whole process with exit
  code 101, as in an Eider program.
- Strings returned as `str` are string literals; they live as long as the program.
- Each header's include guard comes from the library's name (`EIDER_TEMPS_H` for
  `temps.h`), so one C file can include the headers of several Eider libraries, as long
  as they don't export records of the same name.

## Calling back into a program

An ordinary program's `export fn`s are there for the C code it links too (from Eider 0.10.6): C
that needs a function from the program declares `eider_<name>` and calls it.

```c
/* sum.c */
#include <stdint.h>
int32_t eider_price(int32_t item);

int32_t total(int32_t n) {
    int32_t t = 0;
    for (int32_t i = 0; i < n; i++) t += eider_price(i);
    return t;
}
```

```eider,ignore
// app.ei
extern "c" fn total(n: i32) -> i32

export fn price(item: i32) -> i32 { item * 10 }

fn main() uses io, ffi {
    print(unsafe { total(4) })
}
```

```sh
cc -c sum.c && ar rcs libsum.a sum.o
EIDER_CFLAGS="-L." scripts/ei run app.ei -l sum          # 60
```

`scripts/ei emit-header app.ei` prints the declarations for C. What a callback can and can't do:

- **It sees its arguments and nothing else.** Eider has no globals, so a callback can't reach a
  variable of the function that called C, and there is no way yet to pass a handle to the program's
  state through C and back. The types are those of any `export fn`: no List, `String` or `Ref`.
- **A trap ends the process** (exit code 101), even when the program called C inside a
  `Task.catch` or a test: leaving over C's frames would skip whatever C still had to do. A
  `Task.catch` inside the callback contains the callback's own traps.
- **A wait blocks the thread.** A callback that sleeps, joins, receives or reads a socket holds the
  worker thread its task runs on, as the C call around it does. Other tasks go on on other workers.
- C may call back from a thread of its own. The program must still be running: C must not call back
  once `main` has returned.
- **Capabilities.** The compiler can't see that C calls the export, so what the export `uses` is not
  asked of `main`. Declare it on the function that calls C; `--sandbox` allows what `main` declares.
- A `str` that C passes must be NUL-terminated UTF-8 and live as long as the callback uses it.
- The symbol is found by code linked with the program, static or shared, not by a library opened
  later with `dlopen`. If the C code defines an `eider_<name>` itself, it keeps its own.

For JavaScript and the browser, the same `export fn`s become a WebAssembly module:
[WebAssembly](wasm.md).
