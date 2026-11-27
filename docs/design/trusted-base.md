# The trusted base: what the memory-safety claim depends on (#190, #194)

`memory-safety.md` lists the parts of Eider the claim depends on. This file lists what lies *under* them (the third
parties), what is done about each, and records two evaluations: the compile-time interpreter as an
undefined-behaviour checker, and isolating C libraries in another process or a WebAssembly sandbox.

## Third parties

| Dependency | Used for | Trust placed in it | What limits the damage |
|---|---|---|---|
| clang, lld (LLVM) | compiling the generated LLVM IR and linking | the generated code means what the IR says | the `llvms` leg builds every run test with clang 17 to 23; the run tests run under ASan+UBSan and TSan |
| libc (glibc, musl) and the kernel | allocation, threads, files, sockets, `fork`/`exec`, signals | their documented behaviour | outside the claim (`memory-safety.md`); the C core checks every return value and traps |
| AWS-LC (default), OpenSSL 3, LibreSSL | `std/crypto`, TLS | correct cryptography and memory safety of C code | pinned sources (`scripts/fetch-awslc.sh`, hash checked), built with the project's compiler; reached through `core/crypto.ei` |
| `seed/wasm2c.c` and the WebAssembly seed | building the first compiler | the translator keeps the module's meaning | one file, validates its input, checks every memory access, division, table call and the call depth; the fixed point and byte-for-byte reproducibility of the compiler (`seed/README.md`) |
| minisign, OpenSSL (`pkeyutl`) | checking a release signature in `install.sh` and `eider toolchain install` | the signature check | the release key is pinned in the script and in `packages/eider/release.pub` |
| Lean 4 (4.36.0) | checking `proofs/` | the kernel accepts only valid proofs | no `sorry` and no axiom is checked by the release gate |
| CBMC 6.8 | model checking `tests/cbmc/` | its bounded proofs | the bounds are stated with each result in `c-core-audit.md` |
| the libraries Eider's tools use (`vendor.lock`: json, markdown, toml) | the doc and package tools | their behaviour | pinned by commit and hash, hash checked on use |

None of these is part of the claim for the safe subset except clang/lld, libc and the kernel (listed under "Outside
the claim"); the others affect the claim only through a tool (the signature check, the proofs) or a package that
asked for `ffi`.

## The compile-time interpreter as an undefined-behaviour checker

The issue asked to evaluate `compiler/interp.ei` as a Miri-like tool that executes a program and flags undefined
behaviour. The evaluation, from the code:

- It runs the **safe language** on values (copy-on-write lists of small records), with the same checked arithmetic,
  bounds checks and trap messages as the compiled code. There is no memory in which undefined behaviour could
  occur: a write goes through a bounds-checked path, and every operation either has a defined result or a trap. For
  a program in the safe subset it has nothing to flag; what it can find is a *difference* from the compiled code,
  and that is what `tests/safety/diff` does (integers, lists, strings, maps, records, closures, traits).
- It cannot run `unsafe` code or the C core. It refuses every `extern` except the buffer and text helpers of
  `core/sys.ei`, threads, the clock and records with their own `Drop` (E0807). The code where undefined behaviour
  can occur, the C core and foreign libraries, is exactly what it cannot execute.
- Making it model C memory (pointers, provenance, allocation tracking) would mean writing an interpreter for C or
  for the LLVM IR, which is a different project; the tools that already do it for the C core are the sanitizers
  (every verify), the invariant checks (`-DEI_RT_CHECK_INVARIANTS`) and CBMC.

**Decision:** the interpreter stays what it is, the second implementation that the differential check compares with
the compiled code, and is not extended into a UB checker. The way to find undefined behaviour in the C core is
what `c-core-audit.md` records: sanitizers, invariants and bounded model checking.

## Isolating C libraries (#194)

Idea: run an untrusted C library in a helper process, or compiled to WebAssembly (with `wasm2c`, which the
repository already carries), behind the same safe Eider interface, so that a memory error in C cannot corrupt the
program.

**Cost of the boundary.** A request and reply through a Unix socket pair to a helper process, measured on the
development machine (Linux x86-64, one round trip, the helper replies with the bytes it was sent):
16 bytes 8.5 µs, 1 KiB 8.0 µs, 16 KiB 14.9 µs (2,000 round trips each, so rough; the machine was busy with other jobs).

A call that stays in the process costs nanoseconds, so a library called in a hot loop (a hash of a few bytes,
a decoder called per element) would be slowed a thousand-fold or more; one called per request or per file
(a parser, a codec over a buffer, a PDF or image library) pays a few microseconds against work that takes
milliseconds.

**What each isolation gives.**

| | helper process | WebAssembly (`wasm2c`) |
|---|---|---|
| contains a memory error in the library | yes: the process boundary, plus `seccomp`/namespaces if wanted | yes within the module's linear memory; an error corrupts only that memory |
| the library may use files, sockets and threads | yes (restrict with seccomp) | no: only what the host imports provide; most C libraries need porting |
| needs the library's source | no (any binary) | yes (compile to wasm) |
| call cost | microseconds, plus copying buffers | not measured here (a call within the process, plus copying buffers into linear memory) |
| failure of the library | the helper dies: the call returns an error | a trap in the module: the call returns an error |

**What to offer.** Nothing in the language needs to change for the library author: a package granted `ffi` already
presents a safe interface (`docs/site/reference/unsafe-contract.md`). The decision is to offer isolation as a **package-level choice
made by the library's author or the application**, not as a new language feature: a helper-process wrapper
generated for a package's `ffi` surface (requests as `List[u8]`, the types the C ABI already allows), with the
wasm route left for libraries whose source is available and whose needs are small. This is not built in 0.8.1: it
is a design to be taken up when a package needs it. An FFI overrun that stays inside the process is caught only up
to the canary (`S12`); isolation is the way to cover what the canary does not.
