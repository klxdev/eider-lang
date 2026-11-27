# Brief for an external review of Eider's memory-safety claim

For a reviewer who did not write the compiler. The goal is to find a program in the safe subset that has undefined
behaviour, or a place where the claim in `memory-safety.md` is not what the code does. Nothing here is a request to
confirm the design: a counterexample is the useful result.

## The claim under review

> A program accepted by `eiderc` that contains no `unsafe` block and uses no package granted `ffi` cannot read or
> write out of bounds, use memory after it was freed or free it twice, reinterpret a value as another type, read
> uninitialised memory, or have a data race. Integer overflow, a failed bounds check and misuse of a `Ref` are
> *defined*: they trap.

Rules S1 to S13 and the trusted base are in `docs/design/memory-safety.md`.

## Read in this order

1. `docs/design/memory-safety.md`: the claim, the rules, the trusted base, what is checked and what is not.
2. `docs/design/language-semantics.md`: the prose specification of ownership, references, closures and drops.
3. `docs/design/soundness-argument.md`: why the checker's rules give the claim; where each step is proved
   (`proofs/`, Lean 4, stages 1 to 5, no `sorry`) and where it is argued on paper only.
4. `docs/design/c-core-audit.md`: the audit of the C core and what is model checked (`tests/cbmc/`).
5. `docs/design/soundness-policy.md`: how a finding is handled, and the list of past soundness bugs.

## Where to attack first

- **The checker against its model.** The rules are proved sound for the model in `proofs/`; the checker's code
  (`compiler/check.ei`) is not proved to implement them. The rules that changed most recently are the best
  candidates: the protection rule E0308, closure capture, two-phase scalar arguments (E0301), disjoint field
  borrows, mutable aliases derived from a `let`.
- **The LLVM backend** (`compiler/llvm.ei`, `llvm_abi.ei`): it writes IR by hand. A lowering bug breaks drops (S5)
  or the thread rule (S11) without any checker rule firing. Look at drop glue on every exit path and at
  copy-on-write (`uniq_`).
- **The thread crossing points** (S11): `tests/safety/crossing.sh` lists them mechanically; `proofs/Eider/Stage5.lean`
  proves the rule given the list. A crossing the list misses breaks the proof.
- **The C core** (`core/eider_rt.c`, `eider_core.c`, `eider_prof.c`, about 7,000 lines): buffers, strings, the
  reactor, the task scheduler, the process code. Bounded model checking covers the buffer and string functions and
  what `c-core-audit.md` lists.
- **The compile-time interpreter** (`compiler/interp.ei`): a second implementation of the language;
  `tests/safety/diff` compares it with compiled code.

## How to run what exists

- `sh scripts/verify.sh` is the release gate (the corpus of programs that must be rejected, the run tests under
  ASan+UBSan and TSan, the fuzzers, the Lean proofs, CBMC). A container image with every tool is in
  `scripts/release-env/`.
- `eiderc test --compile-fail tests/safety` runs the rule corpus; `SAN=1 scripts/fuzz-check.sh` runs the programs a
  mutation fuzzer got the checker to accept under the sanitizers.
- A finding: a program, `eiderc --version`, the platform and the sanitizer report. Private reports as in
  `SECURITY.md`.

## Out of scope

Code in `unsafe` blocks and in packages granted `ffi`, memory leaks, exhaustion, deadlock, side channels, bugs in
clang, lld, libc and the kernel (see `memory-safety.md`, "Outside the claim").
