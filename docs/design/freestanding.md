# Embedded and freestanding targets (#42)

Status: assessed, not implemented. This note says what a freestanding build mode is, what was
tried, and the work in order. Nothing in the compiler or the core changed for it.

## What "a freestanding build mode with a minimal core" is

The toolchain already has one freestanding target. `core/wasm/` is a second backend of the
runtime contract (`core/RUNTIME.md`) with a C library of its own: `eider_rt.c` (705 lines), `libc.c`
(420 lines: `malloc` over a growing region, `mem*`, `str*`, a small `printf`) and six headers. It is
built with `-ffreestanding -nostdlib`, has no threads (the checker refuses `spawn`, `Task`, `Mutex`
and `Chan`, E0806) and reaches its host through a handful of functions. `build --wasm-core` builds
an ordinary program with `main` on it; its host interface is `core/wasm/host.h`.

So the mode asked for by #42 is that core for a target that is not WebAssembly:

```
eiderc build app.ei --target riscv32-unknown-elf --freestanding -o app.elf      (proposed, experimental)
```

- **No OS layer.** No `core/eider_core.c`: no files, processes, sockets, environment or arguments.
  A program that reaches one of them through std fails to link, with the `ec_*` name (as a wasm
  module fails to instantiate today); the build should turn that into E0806-style errors naming the
  functions, as `build --wasm` does (#151).
- **A host-supplied interface**, in C, that the board's code defines:

  | Function | Meaning |
  |---|---|
  | `void eider_write(const char *p, uint32_t n)` | output (a UART, semihosting) |
  | `_Noreturn void eider_panic(int code)` | the program ended or trapped (halt, reset) |
  | `int64_t eider_now_ms(void)` | a clock; may return 0 |
  | `eider_heap_start`, `eider_heap_end` | two symbols of the linker script: the heap's region |

  Today the same things are `eider_write`, `unreachable`, `eider_now_ms` and
  `__heap_base` with `memory.grow`.
- **No threads**, as for wasm: the same checker rule.
- **The user links.** The output is an object or a static library plus the two core objects; the
  start code, the vector table and the linker script are the board's. A `--freestanding` build
  stops at a relocatable link (`ld -r`), or links with a script given by `-T`.

## What was tried (2026-12-09)

On x86-64 Fedora with clang 23.1.6 and lld, for `riscv32-unknown-elf` (`rv32imac`, `ilp32`),
`riscv64-unknown-elf` (`rv64gc`, `lp64d`) and `thumbv7m-none-eabi`:

1. `eiderc emit-llvm --wasm-core hello.ei` gives the IR of a hello-world for wasm32 (4-byte
   pointers, clang's WebAssembly C ABI). clang compiles that IR for all three targets when given
   `--target` (the module's triple is overridden).
2. `core/wasm/eider_rt.c` and `core/wasm/libc.c` compile for all three with
   `-ffreestanding -fno-builtin -DEI_WASM_CORE -DEI_WASM_SYNTAX_CHECK` (the second macro replaces the
   wasm builtins by three functions to supply). Sizes for `rv32imac` at `-O2`: runtime 18.5 KiB of
   code, C library 3.6 KiB, about 240 bytes of data and bss together; for `thumbv7m` 26.2 KiB and
   4.6 KiB.
3. A link with lld leaves these undefined:

   | Group | Symbols | Where they would come from |
   |---|---|---|
   | the host | `ei_host_write_fd`, `ei_host_in_clear`, `ei_host_in_push`, `ei_host_exit`, `ei_host_mono_ns`, `ec_write_fd`, `ec_out_len`, `ec_out_byte`, `ei_wasm_pages`, `ei_wasm_grow`, `ei_wasm_trap`, `__heap_base` | a third branch of `host.h` (the table above) |
   | compiler runtime | `__divdi3`, `__udivdi3` (rv32); `__aeabi_uldivmod`, `__aeabi_ddiv`, `__aeabi_dmul`, `__aeabi_d2f`, `__aeabi_f2d`, `__aeabi_dcmpun` (thumbv7m); none on rv64 | compiler-rt's builtins for the target, which distributions do not package for bare-metal triples |
   | 64-bit atomics | `__atomic_fetch_add_8`, `__atomic_fetch_sub_8` (rv32) | the reference count is an `atomic_uint_least64_t`; without threads it can be a plain integer |
   | math | `sqrt`, and on the 32-bit targets `ceil`, `floor`, `trunc` | wasm has instructions for them; elsewhere a small libm, or the FPU's `sqrt` |

Nothing was linked to a running image and nothing was run: this machine has no system emulator
(`qemu-system-riscv32`, `qemu-system-riscv64`, `qemu-system-arm`, spike and renode are all absent).

## Why it is not a small step

1. **The C ABI of the target.** The IR and the C runtime call each other with values by value.
   `compiler/llvm_abi.ei` has three lowerings: System V x86-64, AAPCS64, and clang's WebAssembly
   ABI. The WebAssembly one passes every aggregate with more than one scalar leaf by `byval`. RISC-V
   (`ilp32`, `lp64d`) passes an aggregate of up to two registers in registers, and with the `d` ABI
   floating-point fields in FP registers; AAPCS32 splits composites over `r0` to `r3` and the stack.
   An `Option[i32]` or a record of two `i32` passed by value between generated code and C crosses
   differently, so the wasm IR compiled for RISC-V builds, and nothing says that it is wrong. A
   fourth lowering (and a fifth for Arm) is needed, with the
   `compiler/tests/llvm` ABI test run for it under an emulator. This is the largest item.
2. **Pointer size.** The only 32-bit layout is wasm32's. A 64-bit freestanding target (`rv64gc`)
   needs the freestanding core with the 64-bit layouts, which no build combines today.
3. **`libc.c` is written for wasm.** `memcpy`, `memmove` and `memset` are `__builtin_mem*`, which
   are instructions on wasm and calls to themselves elsewhere: they need loops. `malloc` grows with
   `memory.grow`; a bare-metal heap is a fixed region. `host.h` refuses any compiler that is not
   wasm.
4. **The compiler runtime.** A 32-bit target calls helpers for 64-bit division and, without an
   FPU, for all of `f64`. The user's toolchain has to bring them (an embedded LLVM or GCC toolchain
   does); the driver has to find them, as it now does for musl (`find_musl`, #226).
5. **The driver.** `--target` accepts four Linux triples and means a static musl executable. A
   bare-metal triple needs its own path: the freestanding core's units, no link by default, `-T`.
6. **A test that runs.** #42's second criterion is "one embedded target tested in CI or emulation".
   Without that the ABI work cannot be checked at all.

## The work, in order

| Step | What | Size (estimate) |
|---|---|---|
| 1 | `core/wasm` becomes `core/freestanding` in fact: `host.h` gets a bare-metal branch (the table above); `libc.c` gets loop `mem*`, a fixed-region heap, `sqrt`/`floor`/`ceil`/`trunc`; the reference count is not atomic without threads. Checked by compiling for `riscv32-unknown-elf` and by the existing wasm tests (the wasm build must stay byte-identical) | 2 to 3 days |
| 2 | An emulator in the test machines: `qemu-system-riscv32 -machine virt -nographic -bios none -kernel app.elf`, with a 40-line start file, a linker script and a UART `eider_write` under `tests/freestanding/` | 1 day |
| 3 | `llvm_abi.ei`: the RISC-V `ilp32` lowering, and the backend's target `RISCV32` beside `WASM32`; `compiler/tests/llvm`'s ABI test run under step 2 | 1 to 2 weeks |
| 4 | The driver: `--target riscv32-unknown-elf --freestanding` (experimental): the freestanding core's units, `-march`/`-mabi` from `EIDER_CFLAGS`, a relocatable output or `-T <script>`; `sys.ARCH = "riscv32"`, `sys.OS = "none"`; the build cache keys on all of it; unresolved `ec_*` reported as for `--wasm` | 3 days |
| 5 | Docs page `docs/site/tooling/freestanding.md`, a blinking example, the leg in `scripts/verify.sh` (skipped without the emulator) | 1 day |
| later | `riscv64` (64-bit layouts with the freestanding core), `thumbv7m` (AAPCS32, a vector table), no-allocation profiles, interrupt handlers as `export fn` | open |

Step 1 has no user-visible surface and can go first. Steps 3 and 4 are a feature, not a
patch-release change.

## Open questions

- Which target first. `riscv32-unknown-elf` on QEMU's `virt` board needs the least board code and
  no vendor files; `thumbv7m` has the users.
- Whether lengths stay 64-bit. `String` and `List` hold two `i64` beside the pointer on wasm32 (24
  bytes); on a microcontroller that is a cost in every value.
- Whether a trap may return. On wasm a trap is `unreachable` and the instance stays usable; on
  bare metal `eider_panic` does not return. `test` blocks are not available either way (there is no
  `setjmp`, as on wasm).
