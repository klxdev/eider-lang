# A formal model of the safe subset

Part of #246 (workstream G). Nothing here is proved yet. This is the plan for the proof, with the calculus fixed
enough to start: what is modelled, what the theorem says, how the proof is staged, and what tool checks it. It is
written against the rules S1 to S13 of `memory-safety.md`.

## What is proved, and why it is not everything

The theorem is the claim of `memory-safety.md` for a **core calculus** of the safe subset, not for the compiler. A proof about
a calculus does not show that `eiderc` implements the calculus. That gap is closed by the other workstreams (the corpus,
the differential fuzzing against an executable semantics, the C-core checks). The proof's job is narrower and still the one
no test can do: show that **the rules, as stated, are sufficient** (no program they accept can get stuck on a memory
error), including the unusual ones: the protection rule, aliases that write the original, and copy-on-write.

## The calculus (λ-Eider)

Values and places, as in `memory-model.md`:

- **Heap buffers** with a count: a `String`, `List` or `Map` is a pair (buffer id, length) over a store `σ : id → (count, cells)`.
- **Places**: a variable, a field `p.f`, an index `p[i]`, a payload. A place denotes a path from a variable through
  buffers.
- **Bindings**: `let x = e` (a read-only reference to the place `e` when `e` is a non-scalar place, else a copy);
  `let mut x = p` (a mutable alias of the place `p`); `x.copy()` (a fresh deep copy).
- **Calls**: `inout p` borrows the place `p` for the call (S7); closures capture a snapshot, or by reference when they
  run before their call returns (S10).
- **Threads**: `spawn`, `Chan`, `Mutex`, with the crossing rule of S11 (a value is made deeply unique when it crosses).
- **Traps**: bounds, overflow, `Ref` conflicts step to the terminal state `trap`, which is safe.

Out of the first model: `Map` iteration snapshots, `defer`, generics and traits (a monomorphised program is a program
of the calculus), `Ref` and `unsafe`/`ffi`. They are added after the core is proved.

## The theorem, in stages

Each stage is a theorem with its own proof, so the work can stop at any of them with something real.

1. **Typing and progress/preservation without aliases and threads.** Well-typed programs do not get stuck and never read
   out of bounds; every owned buffer is dropped exactly once. (Establishes S1, S5 for the single-threaded, alias-free
   fragment. Standard.)
2. **Copy-on-write is a refinement of value semantics.** A program run with shared buffers and counts is observationally
   equal to one run where every copy is eager. (Justifies the count-based store; the load-bearing invariant is "a buffer is
   written only when its count is 1 after `ensure_unique`".)
3. **The protection rule and `let` references (S6 to S9).** If the checker accepts the program, then at every step the places
   named by a live read-only reference are unchanged and still allocated. This is the novel part: references are *re-derived
   places*, not pointers, so the statement is about paths, not addresses.
4. **Mutable aliases and `inout` exclusivity (S7, S8).** Two live names for overlapping places never allow a write through one
   while the other is read, except through the alias's declared write path.
5. **Threads (S11).** If every crossing deep-uniques, then no buffer reachable from a thread is reachable from another,
   so there is no data race on a count or a cell; `Mutex` and `Chan` are the only shared cells. (Needs the *complete list of
   crossing points* as an input; the corpus and TSan check that list against the implementation.)

## The tool

Lean 4 (core only so far; Mathlib for the finite-map lemmas when stage 2 needs it), because the proof is mostly structural induction over a small
operational semantics and Lean's tactic and automation story is the most maintainable for a small team. Coq is the
alternative if the maintainer prefers it; the statement does not change. **Decided and installed (2026-11-25): Lean 4.36.0** in the Fedora 44 release image (`scripts/release-env/Containerfile`,
`/opt/lean`, hash-checked; no `elan`). The project is `proofs/`; `scripts/proofs.sh` builds it (a verify leg that skips,
with the reason, where Lean is absent):

```sh
podman run --rm --userns=keep-id --user $(id -u):$(id -g) --security-opt label=disable -e HOME=/tmp \
  -v $PWD/proofs:/p -w /p eider-release:44 lake build
```

**Stage 1 is proved** (`proofs/Eider/Stage1.lean`, no `sorry`): for integers, immutable lists, `let` and a checked index,
a typed expression in a fitting environment never gets stuck and its value has its type (`type_safety`); an index outside
the list is a trap and one inside reads exactly that cell (`idx_out_of_range`, `idx_in_range`). It is the smallest
fragment with the memory question in it: it has no aliases, mutation or threads.

**Stage 2 is proved** (`proofs/Eider/Stage2.lean`, 756 lines, no `sorry`): over integer lists with `new`, `copy`, `set` and
`drop`, the copy-on-write semantics (shared buffers with reference counts, an in-place write when the count is 1, a copy
otherwise: `ei_buf_inc`, `ei_buf_dec`, `ei_str_unique`) refines the eager-copy value semantics: every step preserves the
invariant `Inv` (no use after free; every live buffer's count is at least the number of variables bound to it; fresh ids
are fresh) and `denote (cstep s st) = vstep (denote s) st` (`step_refines`, `run_refines`, `cow_refines_value`). The
safety facts the design rests on are lemmas: the in-place branch is taken only when the variable is the buffer's sole
owner (`write_in_place_sole`), the copy branch changes no existing buffer (`write_cow_keeps_buffers`), a release never
frees a buffer another variable is bound to (`release_keeps_bound`). It models one thread; atomic counts and the
crossing rule are stage 5.

**Stages 3 and 4 are proved** (`proofs/Eider/Stage3.lean`, no `sorry`): in a path-based model (a reference is a *place*, a
root variable and a path of indices, re-derived at each use), a write to a place that does not overlap another place cannot
change what the other names (`read_write_ne`); a program the protection rule accepts (no write overlapping a read-only
reference that is used later, S9/E0308) reads through each reference exactly what it read when the reference was bound
(`protection`); a program with an overlapping write is rejected (`protection_rejects_overlap`). Stage 4: a write through
`let mut a = p` is a write to `p` (`alias_is_set`, `alias_writes_original`); two `inout` arguments with non-overlapping
places commute and are independent (`write_comm`, `call2_order`, `call2_exclusive`), and overlapping ones are rejected
(`call2_checked`, E0301). The model covers integers and nested lists; the checker is the rule as stated, not the Eider checker's
code, so the claim that `eiderc` implements the rule is carried by the corpus and the fuzzing, not by this proof.

**Stage 5 is proved** (`proofs/Eider/Stage5.lean`, no `sorry`): with buffers that can hold buffers, copy-on-write steps and a
`send` that deep-copies the buffer graph into fresh ids (to a bounded depth `k`; the copy's shape is not proved, only that its
ids are fresh and closed), the invariant "no buffer is reachable from two threads" holds in every reachable state
(`disjoint_run`), every step's reads and writes of counts and cells stay inside the acting thread's reachable set or fresh ids
(`step_writes`), so two threads never touch one count or cell (`no_race`, `no_race_writes`): the non-atomic counts are
sound. The negative case is a lemma too: sending the shared buffer id without the copy breaks the invariant
(`unsafe_send_breaks_disjoint`), which is why the list of crossing points must be complete. That the compiler's list *is*
complete is not proved: it is tested (`tests/safety/run/s11_crossing_points.ei`, TSan).

All five stages are in `proofs/`; `scripts/proofs.sh` is a verify leg (`memsafe`) that a release requires.

**What the stages do not model, at 0.10.2.** The proofs are unchanged since 0.8.1, and the language has moved away
from two of their simplifications. (1) Stage 3 and Stage 4 model a reference and a mutable alias as a re-derived
place. Since C8.54 a read-only reference through heap memory is a pointer, and since 0.10.2 (C8.113) a mutable alias
is one too: the property that makes a write through such a pointer safe is that its path stays unique (I6 of
`soundness-argument.md`), and no stage states it; a model for it needs Stage 2's counts under Stage 3's references.
(2) No stage has an order of evaluation inside an expression, so the argument snapshot rule (C8.107, C8.115) has no
counterpart, and the four soundness bugs found by the written argument (CB1 to CB4) all lie in what the stages leave
out. (3) Closures, `dyn`, generators and `Ref` are not modelled. These are the next stages, in that order of value:
an ordered operand list with loaded values (it would have stated CB2 and CB3), then pointers with counts (CB1, I6).

## The executable semantics (the "Miri mode"): decision, 2026-11-25

Not built as a separate checked-store interpreter. `compiler/interp.ei` has value semantics by construction (a `Val` is a
copy-on-write List), so adding a store to it would be a second implementation of the runtime, and the evidence it would add is
already collected by cheaper means: the compiled code's invariants checked under `-DEI_RT_CHECK_INVARIANTS`, ASan+UBSan,
the leak legs, the proofs of stages 2 to 5 for the model, and `tests/safety/diff`, which compares the interpreter with the
compiled code on 100,000 integer functions and 25,000 heap-value functions. Reopen if a bug appears that these cannot see.

## (original sketch, kept for the record)

In parallel, and sooner than the proofs: `compiler/interp.ei` is an IR interpreter that already runs comptime programs. Giving it
a **checked store** (every buffer has an owner count, every access is range-checked against the live allocation, every
reference carries the path it names, and the protection rule is re-checked on each write) makes it an executable version of the
calculus above. Running the whole test corpus and the fuzzer's accepted programs through it, and comparing with the LLVM
backend, gives the differential test of workstream C and the evidence that the calculus and the compiler agree.

## Work, in order

1. Fix the grammar and the store of λ-Eider in this file (the part above is the sketch); get it reviewed.
2. Decide the tool; install it; set up `scripts/proofs.sh` and a verify leg that skips with a reason when it is absent.
3. Stage 1, then 2 (they are routine), then 3 (the contribution). Each stage lands with its theorem statement even before
   the proof is complete, marked `sorry`/`admit`, and the leg reports how many are left.
4. The checked-store interpreter, in parallel with 2 to 3.
5. Stages 4 and 5, then the extensions listed under "Out of the first model".

Estimated effort for stages 1 to 3 by someone fluent in a proof assistant: a few months; by someone learning it, a year.
That is why the plan is staged, and why the executable semantics comes first.
