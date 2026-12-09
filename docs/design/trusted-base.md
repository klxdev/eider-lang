# The trusted base: what the memory-safety claim depends on (#190, #194)

`memory-safety.md` lists the parts of Eider the claim depends on. This file lists what lies *under* them (the third
parties), what is done about each, measures the unverified C and assembly of the core as 0.10.2 ships it, and records
two evaluations: the compile-time interpreter as an undefined-behaviour checker, and isolating C libraries in another
process or a WebAssembly sandbox.

## Third parties

| Dependency | Used for | Trust placed in it | What limits the damage |
|---|---|---|---|
| clang, lld (LLVM) | compiling the generated LLVM IR and linking | the generated code means what the IR says | the `llvms` leg builds every run test with clang 17 to 23; the run tests run under ASan+UBSan and TSan |
| libc (glibc, musl) and the kernel | allocation, threads, files, sockets, `fork`/`exec`, signals | their documented behaviour | outside the claim (`memory-safety.md`); the C core checks every return value and traps |
| AWS-LC (default), OpenSSL 3, LibreSSL; since 0.10.2 BoringSSL and AWS-LC-FIPS 3.1.0, both opt-in | `std/crypto`, TLS | correct cryptography and memory safety of C code (BoringSSL: C++ too, and a program on it links libstdc++) | pinned sources (`scripts/fetch-awslc.sh`; `core/crypto/boringssl/PIN` and `core/crypto/awslc-fips/PIN`: tag, commit, archive SHA-256), built with the project's compiler (AWS-LC-FIPS with its own CMake build, as its security policy requires); reached through `core/crypto.ei` and one glue file; `tests/crypto/run.sh` on every backend that is built |
| the Linux kernel's io_uring, namespaces, netlink and TUN/TAP interfaces (0.10.2) | file I/O of tasks; `std/namespace`, `std/netlink`, `std/tun` | their documented behaviour; the core carries its own copies of the io_uring structures (no liburing, no kernel header newer than the build machine's) | `EIDER_IO_URING=off` and the system-call fallback; the namespace code needs the capability `sysadmin` |
| zig (as a C cross compiler), qemu-aarch64 | running `tests/core/task_test.c` for x86-64 musl and AArch64 | nothing in a shipped program; a wrong emulator could hide a bug of the AArch64 switch | the leg is reported as built-only or skipped when they are absent (`tests/core/run.sh`) |
| `seed/wasm2c.c` and the WebAssembly seed | building the first compiler | the translator keeps the module's meaning | one file, validates its input, checks every memory access, division, table call and the call depth; the fixed point and byte-for-byte reproducibility of the compiler (`seed/README.md`) |
| minisign, OpenSSL (`pkeyutl`) | checking a release signature in `install.sh` and `eider toolchain install` | the signature check | the release key is pinned in the script and in `packages/eider/release.pub` |
| Lean 4 (4.36.0) | checking `proofs/` | the kernel accepts only valid proofs | no `sorry` and no axiom is checked by the release gate |
| CBMC 6.8 | model checking `tests/cbmc/` | its bounded proofs | the bounds are stated with each result in `c-core-audit.md` |
| the libraries Eider's tools use (`vendor.lock`: json, markdown, toml) | the doc and package tools | their behaviour | pinned by commit and hash, hash checked on use |

None of these is part of the claim for the safe subset except clang/lld, libc and the kernel (listed under "Outside
the claim"); the others affect the claim only through a tool (the signature check, the proofs) or a package that
asked for `ffi`.

## The C core and its assembly at 0.10.2

`memory-safety.md` counted "about 6,900 lines" of C at 0.7.7. The core has grown since, and 0.10.2 adds the kinds of
code that are hardest to check: assembly, raw system calls, and memory mapped and unmapped by hand. Sizes are `wc -l`
on the files of this release (2026-12-09), comments and blank lines included; the 0.8.2 figures are from the tag.

| File | Lines | At 0.8.2 | What it is |
|---|---|---|---|
| `core/eider_rt.c` | 3,607 | 2,974 | buffers, strings, traps, threads, the task scheduler, the context switch, task stacks, channels, the reactor |
| `core/eider_core.c` | 3,888 | 2,897 | the operating-system layer: files, descriptors, sockets, DNS, readiness, parkers, io_uring, processes, namespaces, atomic cells |
| `core/eider_prof.c` | 1,152 | | the profiler (linked only with `--profile`) |
| `core/eider_rt.h`, `eider_core_ext.h`, `eider_float.inc`, `eider_sip.inc` | 738, 26, 462, 81 | | the inline count operations and the ABI; float printing; SipHash |
| `core/crypto/eider_crypto.c`, `.h` | 1,023, 152 | | the glue to the crypto backend (linked only by a program that imports `core/crypto`) |
| `core/wasm/eider_rt.c`, `libc.c`, `marshal.c` | 705, 420, 77 | | the runtime of WebAssembly builds |

The three files every native program links are 8,647 lines. The parts added or rewritten for 0.10.2, each with the
lines of its section in the file and what exercises it. "Sanitizers" means the `asan+ubsan` and `tsan` legs of
`tests/core/run.sh`, which run only where the toolchain has the sanitizer runtimes and only in the qualification scope
(`EIDER_SANITIZERS=0` leaves them out); they do not run on the development machine this was written on, so what is
said here about them is what the script does, not a result seen for this document.

| Part | Where, size | Exercised by | Not covered |
|---|---|---|---|
| **Context switch, x86-64** (present since the lightweight tasks; audited as R2 in `c-core-audit.md`) | `eider_rt.c` "context switch": 119 lines for both architectures and `ctx_make`; 18 instructions of assembly with `ei_ctx_boot` | `task_test.c` (25 tests) in the legs `task O2`, `task hooks` and, for comparison, `task ucontext`; the x86-64 musl build through zig; the sanitizers run the same test with this switch (`-DEI_TEST_SANITIZED`, with the fiber annotations `__sanitizer_start_switch_fiber` and `__tsan_switch_to_fiber`) | assembly is outside CBMC and the C analyzers; the switch saves `rbp rbx r12 to r15` and not the MXCSR and x87 control words, which is right only while no code that parks changes them: not audited |
| **Context switch, AArch64** (new, #179: before, AArch64 used `ucontext`) | the same section; 30 instructions with `ei_ctx_boot`: `x19` to `x30`, `d8` to `d15` and the stack pointer in a 160-byte frame | `task_cross aarch64-linux-musl` and `aarch64-linux-gnu`: built with zig, checked to contain `ei_ctx_switch` and no `swapcontext`, and run under `qemu-aarch64` when that is installed (the glibc build only with `QEMU_LD_PREFIX`); on an AArch64 machine the ordinary `task` legs | **not run under ASan or TSan unless the tests run on an AArch64 machine**; under emulation only functional behaviour is seen; without zig the leg is a skip, without qemu the code is built and not run; no audit of the kind R2 was for x86-64; FPCR is not saved (as for MXCSR above) |
| **Stack slabs** (new, #181) | `eider_rt.c` "stacks": 219 lines; `mmap` of 32 `[guard, stack]` pieces with no access, `mprotect` on first use, `madvise` and `munmap` by hand; a cache of 64 hot stacks | `task_test.c` `test_slabs`, `test_stack_reuse`, `test_spawn_join_local` (the `hooks` build counts slabs and wake-ups); invariant I6 under `-DEI_RT_CHECK_INVARIANTS` (2 assertions in this section, 12 in the file); `compiler/tests/run/stack_overflow*.ei` for the guard; the sanitizers | no CBMC harness (it is `mmap` arithmetic and locking, not sequential buffer code); an error here is a use after unmap of a live task's stack, the class of the S0 bug of 0.7.9; the R2 audit predates the slabs and was not repeated |
| **Scheduler changes** (#181, #180: a spawn kept on the spawner's worker with a delayed wake-up; `ei_spawn_dedicated`) | `eider_rt.c` "run queues", "the worker loop", "task start and end" (lines 1370 to 2130) | `task_test.c`; `tests/std/task.ei`, `tasks.ei`, `task_thread.ei`, `pool_drop.ei`; the TSan runs of `tests/std/run.sh` (14 programs, 3 runs each by default) | lock-free and timing-dependent code: TSan sees only the interleavings that happen; CBMC does not cover the run queues (`c-core-audit.md`) |
| **io_uring file I/O** (new, #41) | `eider_core.c` "io_uring": 334 lines, 4 raw `syscall` sites, the ring mapped and its structures declared by hand; "file operations of a task": 259 lines | `tests/core/uring_test.c` (409 lines): the same workload as `ring`, `cold`, `wring`, `off`, under seccomp filters that answer `EPERM` and `ENOSYS` to `io_uring_setup`, on threads, and with `epoll_pwait2` refused; legs `uring O2`, `uring ucontext` and the sanitizers; `tests/std/fs_tasks.ei` three ways and under TSan | no CBMC harness; a buffer is freed only after its completion is seen, which is argued in decision C953 and tested, not proved; kernels older than the build machine's are covered only by the two refusal cases |
| **Nanosecond timers** (#53) | `eider_core.c` "readiness" and "parkers", `eider_rt.c` "the reactor": `epoll_pwait2`, `ppoll` and the fallback | `uring_test.c` case `nopwait2`; `tests/std/timer_fine.ei`, `lock_deadline.ei`; the timer heap's CBMC harness (`tests/cbmc/timer_heap.c`) is unchanged | the conversion and rounding code has no harness of its own |
| **Namespaces, TUN/TAP, netlink** (new, #245) | `eider_core.c`: about 250 lines (`ns_clone_flags`, `write_once`, `ns_map_self`, `ec_spawn_ns` to `ec_tun_persist`, the helper thread `ns_job_*`) plus the namespace branch of `spawn_impl`; 10 externs in `core/osadmin.ei` (44 lines), all behind `sysadmin` | `tests/core/ns_test.c` (345 lines) in every `core` leg (O2, hardened, `dns-hook`, the sanitizers); `tests/std/namespace.ei`, `netlink.ei`, `tun.ei` | the parts that need user namespaces are skipped where the system refuses them (the test's last line says how many checks ran), so on such a machine only the argument checks run; the netlink message builder and parser are safe Eider (`std/netlink.ei`, 987 lines) and not part of this base |
| **Crypto glue and backends** (#65, #66) | `core/crypto/eider_crypto.c`: 1,023 lines, unchanged in kind; BoringSSL and AWS-LC-FIPS are third-party code a program links only when it asks for that backend | `tests/crypto/run.sh`: RFC, CAVP and Wycheproof vectors, cross-backend equality, `fips-indicator.c`; `--san` runs the RFC vectors with the glue and the program under ASan+UBSan | the backends themselves are not instrumented; a backend that is not built is a `skip` |
| **`Atomic` cells freed by `Drop`** (C940), **`Drop` with `uses ffi`** (C949) | `eider_core.c` "atomic cells"; any package granted `ffi` | `tests/std/atomic.ei` (also under TSan) | a package's own `drop` with `ffi` is that package's unsafe code |

What this adds up to: the new C and assembly is tested and, on the machines that qualify a release, run under the
sanitizers, with one exception (the AArch64 switch); none of it is model-checked, and none of it was audited the way R2,
R3 and R5 audited the code it replaces or extends. The bounded proofs of `tests/cbmc/` cover the same ten harnesses
as at 0.8.1. An audit of the slabs and of both switches, and a way to run the AArch64 task tests under a sanitizer,
are the open items for #190.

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
wasm route left for libraries whose source is available and whose needs are small. This is not built in 0.8.1, nor in
0.10.2: it is a design to be taken up when a package needs it. An FFI overrun that stays inside the process is caught only up
to the canary (`S12`); isolation is the way to cover what the canary does not.
