# Memory safety: the claim, the rules, the trusted base

Status: **specification, first version** (#246). Nothing here is a proof. It says what Eider claims, which rule
enforces each part, what is checked today, and what is not yet. `memory-model.md` explains the design; this file is
what a reviewer or an auditor checks it against. The neighbouring documents: `language-semantics.md` (what the rules
mean, precisely: ownership, references, `inout`, closures, drops, #187), `soundness-argument.md` (the written argument
that the reference and aliasing rules are sufficient, with what a reviewer should attack first, #188),
`formal-model.md` (the Lean proofs), `c-core-audit.md` (the C core) and `soundness-policy.md` (how a violation is
handled).

**Soundness bugs found by the written argument, fixed in 0.8.1.** Writing `soundness-argument.md` found two programs
the checker accepted at 0.8.0 and earlier that used memory after it was freed (#250, CB1: `List.swap` was not noted as a
write, so a pointer reference into a shared List was not refreshed; #251, CB2: an earlier read of a place in a call was
not protected from a later argument that takes `inout` of it). Both are fixed (`W_SWAP`; a snapshot of the earlier read) with
run tests `tests/safety/run/s9_swap_shared_list.ei` and `s9_earlier_read_later_inout.ei`; the reproductions and the
reasoning are in `soundness-argument.md` section 5.

**Soundness bugs found at 0.10.2 and fixed (#273).** Re-checking the specification against the code of 0.10.2 found
two more shapes of program that the checker accepted and that used memory after it was freed. Both were older than
0.10.2: **CB3**, the defect of #251 in the expression forms its fix did not reach (the receiver of a builtin, `Ref` or `dyn`
method, a call through a fn value, tuple, List and array literals, a comparison: an operand is read before a later
operand that frees it); and **CB4**, a `dyn` method with `inout self`, which wrote in place without copy-on-write
and was not checked by the protection rule. Fixing them found three more of the same family: a `match` guard that
writes the place its arm's bindings refer to, an `inout` place of a call through a fn value that was not
bounds-checked, and a later argument of a declared call that hides its call inside a tuple, a literal, an index, a
field or an interpolated string. All are fixed and tested (S7 and S9 below). The fix applies the snapshot rule
form by form; that every form is covered was established by reading the checker, not by a proof
(`language-semantics.md` section 12, `soundness-argument.md` sections 5 and 6).

## The claim

> A program accepted by `eiderc` that contains no `unsafe` block and uses no package granted `ffi` cannot read or
> write out of bounds, use memory after it was freed or free it twice, reinterpret a value as another type, read
> uninitialised memory, or have a data race. Integer overflow, a failed bounds check and misuse of a `Ref` are
> *defined*: they trap.

This holds **unless the trusted base below is wrong**. A violation of the claim in the safe subset is a *soundness
bug*, whatever its cause, and is handled by `soundness-policy.md`.

### Outside the claim

- Code inside `unsafe` blocks or in a package granted `ffi`, and the C it calls (what such code promises: [the unsafe contract](../site/reference/unsafe-contract.md)).
- Memory leaks, stack and heap exhaustion (a defined crash: "Stack overflow" in `core/RUNTIME.md`), deadlock,
  starvation, logic errors, timing and other side channels.
- A trap that is *contained* (`Task.catch`, a pool job): the frames it abandons are not dropped (a leak, and a lock
  they held stays held, or is poisoned: C903). That is safe, not tidy.
- Bugs in clang, lld, libc or the kernel.

## The rules

Each rule has an ID, the mechanism that enforces it, and its tests (files in `tests/checks/fail` and
`compiler/tests/check/fail` that expect the code, counted on 2026-11-23; run-time rules cite their run tests).
`tests/safety/` (below) holds the tests written for this specification.

| ID | Rule | Enforced by | Tests today |
|---|---|---|---|
| S1 | Every index into an array, `List`, `String` or `str` is checked; a failed check traps | run time (`core/eider_rt.c`, "Conversions and bounds"); E0503 for a constant index into an array | 5 (E0503), `compiler/tests/run/traps*.ei`, ASan+UBSan legs |
| S2 | Arithmetic that overflows traps; `+% -% *%` wrap; `as` is checked; a constant shift out of range is rejected | run time ("Integer arithmetic"); E0501, E0502, E0505 | 6 (E0505), `tests/run/int16_overflow.ei` |
| S3 | There is no null: absence is `Option` | the type system | all of `std` |
| S4 | A binding is initialised where it is declared: there is no declaration without a value | the parser (E0001: `let x: i32` expects `=`) | `tests/safety/fail/s4_*` |
| S5 | Every owned value is dropped exactly once, on every exit path (end of block, `return`, `break`, `continue`, `?`); `defer` runs with the block's drops | the checker (`S_DROP` on every exit path); copy-on-write counts in the runtime ("Shared buffers") | the leak leg (`-DEI_RT_COUNT_ALLOCS`: every run test ends with no outstanding allocation) |
| S6 | A reference (`let x = place`) lives inside its scope: `inout` is not a type and cannot be a field, a result or a type argument | E0302 | 2 |
| S7 | A place passed `inout` cannot be borrowed again in the same call; an operand read before a later operand that can write the same variable is a counted copy | E0301; the argument snapshot (`snap_read`, `later_may_write`) | 16; `tests/safety/run/s9_earlier_read_later_inout.ei`, `tests/run/arg_snapshot_root.ei`; since #273 in every expression form that reads an operand before another (builtin, `dyn` and fn-value calls, literals, comparisons; a handle receiver is read after arguments that can write its variable): `tests/safety/run/s7_operand_snapshot_*.ei`, `tests/safety/fail/s7_dyn_inout_self_read_as_an_argument.ei`, `tests/run/operand_*.ei`, `tests/run/fn_value_inout_bounds.ei` |
| S8 | A write to a place requires `let mut`, a writable parameter or an `inout`; a mutable alias cannot be made of a read-only place | E0303, E0307 | 28 + 8 |
| S9 | The **protection rule**: while a read-only reference is used later, no write may change what it names; a reference or mutable alias that is a pointer (through a List element, a Box, a record with its own `Drop`) is set again after anything that may have moved its buffers, and a mutable alias's path is kept unique (0.10.2) | E0308; `S_ADDR` after writes and after statements that may share a buffer | 35; `tests/run/ref_pointer.ei`, `tests/run/alias_pointer.ei`; since #273 a `dyn` method with `inout self` is a write like a static one, and a guard that writes the place its arm's bindings refer to is rejected: `tests/safety/run/s9_dyn_inout_self.ei`, `tests/safety/fail/s9_dyn_inout_self_while_a_reference_is_used.ei`, `tests/safety/fail/s9_guard_frees_the_payload_its_arm_binds.ei`; since 0.10.4 a value may be read in place without being a reference (a matched `get`, a part of a `get`, a `for` variable, a binding of a temporary: [projections.md](projections.md), "Why it is sound"), only where no write can reach its holder and never through a writable binding: the 19 `tests/safety/fail/s9_*` cases of E0303 and E0307 named there, `tests/safety/run/s9_matched_get_then_write.ei`, `s9_matched_get_then_write_in_an_expression.ei`, `s9_binding_reads_a_temporary.ei`, `s9_field_of_a_get.ei`, `s9_method_on_a_get.ei`, `s9_get_under_ref_and_mutex.ei`, `s9_value_read_in_place_crosses_to_a_thread.ei`, `s9_defer_writes_after_a_value_read_in_place.ei`, and `tests/safety/diff/gen4.ei`; a `get` whose value has a `Drop` of its own anywhere in it is never read in place, so no `drop` runs earlier than it did: `s9_drop_time_of_a_get.ei`, `s9_drop_time_of_a_binding.ei`, `s9_drop_closes_a_descriptor.ei`, and nested `get`s: `s9_get_in_the_index_of_a_get.ei`, `s9_names_declared_in_an_arm.ei`; since #279 (0.10.6) a reference is in use until the access through it is made, so an operand of the same expression that runs before that access is checked like a write before a later use (docs/compiler.md, "C8.121"): `tests/safety/fail/s9_an_index_frees_what_the_reference_points_into.ei`, `s9_a_pushed_value_replaces_the_variant_of_a_mut_binding.ei`, `s9_an_argument_frees_what_an_inout_alias_points_into.ei`, `tests/checks/fail/e0308_operand_*.ei`, `tests/safety/run/s9_alias_unique_again_after_an_operand_shares.ei`, `s9_reference_set_again_after_an_operand_moves.ei`, `s9_reference_read_before_an_operand_writes.ei`, and `tests/safety/diff/gen5.ei` |
| S10 | A closure captures a snapshot; one that runs before its call returns captures by reference; a closure that would capture a reference and outlive it is rejected | E0308 (closure capture), the checker | `e0308_closure_captures_reference.ei` and others |
| S11 | Threads share mutable state only through `Mutex[T]` and `Chan[T]`; a value sent to a thread is moved or made unique first, so no reference count is shared by two threads; a `Ref` cannot cross (E0411) | the checker (E0411) + the runtime (uniqueness before crossing, `core/RUNTIME.md` "Threads") | 6 (E0411); `tests/safety/fail/s11_*`; `tests/safety/run/s11_crossing_points.ei` (every crossing point, under TSan where it works: 6 runs clean in the Fedora 44 container); `tests/run/threads.ei` |
| S12 | C is called only from a package granted `ffi`, inside `unsafe`, with C-safe types; a `List[u8]` goes to C as pointer and length; a package with an `[ffi]` table binds only the symbols it lists (the contract: `docs/site/reference/unsafe-contract.md`) | E0201, E0204, E0802, E0803, E0814 | 36 + 4 + 9 + 18 + 1 (E0814), `tests/safety/fail/s12_*` |
| S13 | A trap, a stack overflow and an out-of-memory failure end the process or the contained task in a defined way; none is undefined behaviour | `ei_trap`, the guard page, `"probe-stack"="inline-asm"` ("Stack overflow") | `compiler/tests/run/stack_overflow*.ei`; #196 |

## The trusted base

The claim depends on all of these being correct. Each has one line on how it is checked, and where it is weakest.

| Part | Size | How it is checked | Weakest point |
|---|---|---|---|
| The checker (`compiler/check.ei`) and the rules above | the largest file of the compiler | the compile-fail corpus, the fuzzer, the self-hosting fixed point | the rules are modelled and proved sound for the model (`proofs/`, stages 1 to 5), but the checker's code is not proved to implement them; 0.7.7 still changed the rules (#183, #198, #219) |
| The LLVM backend (`llvm.ei`, `llvm_abi.ei`) and clang/lld | | every run test through ASan+UBSan and TSan, the llvms leg (clang 17 to 23) | the backend writes IR by hand; a lowering bug breaks S5 or S11 without any checker rule firing |
| The C core (`core/eider_rt.c`, `eider_core.c`, `eider_prof.c`) | 8,647 lines at 0.10.2 (about 6,900 at 0.7.7), including a context switch in assembly for x86-64 and AArch64 | `tests/core/` (rt_test, core_test, os_test, ns_test, task_test, uring_test, the profiler tests), ASan+UBSan and TSan builds; `trusted-base.md` has the parts added in 0.10.2 and what covers each | **it is C**: no language rule covers it; buffer and count code is the most sensitive (`ei_buf_*`, `ei_str_*`, list growth, map); the newest parts (stack slabs, io_uring, the AArch64 switch, the namespace calls) are tested but neither audited nor model-checked, and the AArch64 switch runs under no sanitizer unless the tests run on AArch64 |
| The comptime evaluator (`compiler/interp.ei`) | | compile-fail and run tests | an IR interpreter that implements the language a second time |
| The seed path (`seed/eiderc.wasm`, `wasm2c`) | | the self-host fixed point, byte-for-byte reproducibility | a miscompiled seed is a miscompiled compiler |
| `unsafe` and `ffi` code | 198 mentions of `unsafe` and 188 `extern "c"` declarations at 0.10.2, **all in `core/*.ei`; none in `std/`**; since 0.10.2 a package's `drop` may use `ffi` (C949) | review; per-package `ffi` grants | C can write past the end of a buffer it was given: an overrun of up to 64 bytes in an `inout List[u8]` of a foreign extern is caught when the call returns (canary, `ei_ffi_guard_*`); reads and wild stores are not |
| libc, the kernel | | | |

## What is checked, and what is not

Checked today: the rules above by the corpus; every run test under ASan+UBSan, and under TSan where the system's TSan
works (Fedora 45's does not: `longjmp`; the Fedora 44 container in `scripts/release-env/` does); the C core under the
same sanitizers; a mutation fuzzer for the compiler (`packages/fuzz`).

Also checked now (#246): the programs the checker accepts are built and run under ASan+UBSan with the C-core invariant
checks (`SAN=1 scripts/fuzz-check.sh`; 60,000 mutants, 4,468 programs run, no report, 2026-11-23); the compile-time
interpreter is compared with the compiled code on 100,000 generated total integer functions and on generated programs over
lists, strings, maps, records, closures (snapshot captures, nesting, function values) and trait dispatch (`tests/safety/diff`, no
difference); an overrun by C of an `inout List[u8]` is caught (S12); the process code of the C core was audited
(`c-core-audit.md`, two bugs fixed).

Written down now (#187, #188): the prose specification of ownership, references, `inout`, closures and drops
(`language-semantics.md`) and the argument that the reference and aliasing rules are sufficient
(`soundness-argument.md`: five invariants, the three questions the issue named settled, and two defects found). The
argument has **not** been reviewed by anyone who did not write the rules (#195), and the models in `proofs/` do not
cover pointer references, evaluation order inside a call, or closures. Both documents were re-checked against the
code for 0.10.2 (mutable aliases that are pointers, the narrowed argument snapshot, generators, `Mutex.modify`);
that is how CB3 and CB4 were found (both fixed by #273). The models are unchanged since 0.8.1.

**Not yet** (open parts of #246): an enumeration, from the grammar and not from reading the checker, of every expression form that reads an operand before another (the CB3 family; its known members are fixed and in the corpus); a proof that the compiler's list of thread crossing points is complete (today: handle counts
(`Task`, `Mutex`, `Chan`) are atomic; buffer counts are not, every crossing point applies a generated `own_` glue that makes the
value deeply unique, and `proofs/Eider/Stage5.lean` proves that this is sound *if the list is complete*; the crossing points are
tested under TSan, but a point nobody thought of would not be); a proof that `eiderc`'s checker and runtime implement the
calculus (the proofs are about the rules as stated); a differential check wider than integers, lists, strings, maps, records, closures and traits
(threads); CBMC for the rest of the C core (done within stated bounds: the buffer and string functions, the reactor's timer heap, the channel queue, `ei_str_push_u64/i64/quoted`, the wait queue of a channel, `task_unpark`, and the core's `arg`, `out_*` and `spawn_env`; not done: the f-string integer and padding code (`fmt_int`, `fmt_pad`, `ei_str_pad`), the descriptor lists, the run queues and the parker's context switching, which exhaust 8 GB at the smallest useful bounds or are not sequential code (`c-core-audit.md` has each reason); every bound is the one that finished, not a proof for all sizes); a detector for an FFI overrun beyond the canary, for reads, or for buffers C keeps.

Required of every release (`docs/site/tooling/releases.md`): the rule corpus, sanitizer fuzzing of accepted programs, the Lean
proofs (no `sorry`) and the CBMC harnesses all run and pass.

## Where the rules are tested for this specification

`tests/safety/fail` holds programs that **must be rejected** and `tests/safety/pass` programs that **must be
accepted**, each file named for its rule (`s9_*`). Run with `eiderc test --compile-fail tests/safety` (part of
`scripts/verify.sh`). A rule with no file in both directories is a gap, and the leg says so.
