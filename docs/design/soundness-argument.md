# A soundness argument for the reference and aliasing rules

Status: **written argument, second version (re-checked against 0.10.2), not yet reviewed by anyone who did not write
the rules** (#188, part of #246).
It argues that a program the checker accepts cannot reach undefined behaviour through references, aliasing, closures,
`inout` calls or copy-on-write, in the safe subset (no `unsafe`, no package granted `ffi`). It is written to be attacked:
section 6 lists what a reviewer should try first, and section 5 records two places where the argument *failed* while it
was being written. Those were real defects in the checker (soundness bugs, #250 and #251, handled under
`soundness-policy.md`): the claim of `memory-safety.md` did **not** hold at 0.8.0 for the accepted programs of
section 5. Both are fixed in 0.8.1; each section 5 entry says what was changed.

**At 0.10.2 the claim did not hold either, until #273.** Re-checking the argument against the code of 0.10.2 found two more
defects, CB3 and CB4 in section 5, both use-after-free in accepted programs and both older than 0.10.2 (the same code
is in the 0.8.2 sources). Both are fixed by #273 (C8.116), together with three defects of the same family found while
fixing them (section 5, "Found with CB3 and CB4"). Sections 2 to 4 are
brought up to the rules of 0.10.2 (mutable aliases that are pointers, C8.113; the argument snapshot rule, C8.107,
C8.115 and C8.116); section 8 says for each step whether it is argued, only tested, or open. What #273 leaves is not
a known unsound program but an unproved enumeration: the snapshot rule is applied expression form by expression
form, and that no form is missing was established by reading `check.ei` (section 6, point 2).

It depends on `language-semantics.md` for what the rules are, and on `formal-model.md` and `proofs/` for what is
machine-checked. Rule IDs S1..S13 are those of `memory-safety.md`.

## 1. What is argued, and what is not

**Argued here:** S5 (drops), S6 to S10 (references, `inout`, writes, the protection rule, closures), the part of S1 that
depends on references (a reference's place still denotes a live, in-range element), and the interplay of those with
copy-on-write buffers. S11 (threads) is argued in section 4 only as far as the references and closures are concerned.

**Not argued here** (trusted, see `memory-safety.md` "The trusted base"): the backend (`llvm.ei`, clang/lld) lowering
each IR statement as specified; the C core (`core/eider_rt.c`) implementing `ei_buf_*`, `ei_str_unique` and the
Ref state check as specified; the comptime interpreter; `unsafe` and `ffi`.

**Method.** Section 2 fixes a small model of the store and the checker's analysis. Section 3 states six invariants (I6 is new at 0.10.2) and
shows, rule by rule and write by write, that each accepted construct preserves them. Section 4 settles the three
questions the issue named. Section 5 reports the defects. Section 7 maps every step to what `proofs/` already proves.

## 2. The model

**Store.** A variable is a *slot*. A heap value in a slot is a *handle* `(buffer, len)`; a buffer `B` has a count
`n(B)`, equal to the number of owning handles that name it, and cells that may hold handles to other buffers.

**Places and paths.** A place is `root . steps` with steps `field f`, `index i`, `payload v.f`, `deref`
(`language-semantics.md` section 1). `addr(p)` is the address the place denotes now: starting at the root slot, follow
each step; a step *through heap* (an index of a List, a deref of a Box, a field of a record with its own Drop) goes
through a buffer.

**Events that change the store** (every statement of the checked IR is one of these; the checker's `note_writes`
classifies them):

- `store(p, v)`: assignment, compound assignment, `replace`, `take` (`S_STORE`).
- `resize(p)`: `push`, `pop`, `insert`, `remove`, `truncate`, `extend`, `remove_range`, `clear`, Map and String growth.
- `inout(p)`: a place passed `inout` to a function, method, closure call or `show`; the callee may do anything to `p`
  that a `store` or `resize` of `p` and of its sub-places could do (and to nothing else: no other path reaches `p`, see
  I4).
- `swap(p, i, j)` (noted since 0.8.1 as a write that moves buffers and frees nothing).
- `alias(p)`: the binding of a mutable alias that is a pointer, which unshares along `p`'s path and writes no cell
  (since 0.10.2).
- `drop(x)`: the end of a variable's scope, which releases the handle it owns.
- `clone`/`share`: increments `n(B)`; never moves or frees.

**The unshare law (CoW-1).** Each event of the first four kinds on a place `p`, and `alias(p)`, first *unshares along `p`'s path*: for each
buffer `B` on the path from the root to the written cell, if `n(B) > 1`, a copy `B'` replaces `B` in the owner's
handle, `n(B) -= 1`, `n(B') = 1`. So an event changes (a) the cells it writes, (b) the *identity* (address) of the
buffers on its path, and nothing else that is reachable only from other handles. A buffer is freed only when `n(B)`
reaches zero, by `drop`, by overwriting or removing its last owning handle, or by `clear`/`truncate`/`remove*` of the
cells that hold handles to it.

**References.** A reference `r` is `(root, steps)` with the indices already evaluated and bounds-checked at the binding.
A *place-reference* is re-derived from the root at every use; a *pointer-reference* (path through heap; read-only, or
since 0.10.2 a mutable alias) caches
`addr(r)` in a local and is correct as long as the cached address equals `addr(r)`. A read through a pointer needs
only that. A *write* through a pointer (a mutable alias) needs more: the write does not unshare the buffers above the
pointer, so every buffer on the alias's path must already have count 1 (I6).

**Loaded values.** Reading a place of an owning type into a temporary (`S_READ`: an operand of a call, a receiver, an
element of a literal) copies the handle and takes no count. The temporary is valid while the buffer it names is
alive and not moved. This is the object CB2 and CB3 are about.

**The analysis.** For each function with references: the set `L(e)` of references live after each noted event `e`
(`protect`), then for a noted write `w` and `r ∈ L(w)`: `invalidates(r, w)` and `overlaps(r, w)` as defined in
`language-semantics.md` section 4. Paths are compared with any two indices equal; this makes the relations
over-approximations of the real ones, in the safe direction.

## 3. Invariants and their preservation

**I1 (ownership).** Every handle held by a live slot, element, record or environment contributes exactly one to the
count of the buffer it names, and every owned slot is dropped exactly once on every exit path.

*Argument.* Counts change only by `clone`/`share` (`take`, `S_CLONE`), by `drop`, and by the unshare law (a handle
moved from `B` to `B'`). The checker registers a slot as owned where it is declared (`register`) and each exit statement
(`return`, `break`, `continue`, `?`, end of block) is emitted by `pop_frame`/`unwind` after the drops of all frames it
leaves, so the drops are on every path; a move out of a slot (`take` of a fresh temporary, `cancel`) removes it from
the frame, so a value is dropped by exactly one owner. A `defer` runs with its block's drops. *Evidence*: Stage 2 proves
the count invariant for one thread (`Inv`, `step_refines`, `release_keeps_bound`); the leak legs run every run test with
allocation counting. *Paper only*: that `unwind` is reached on every exit form the language has (`?` and `match`
failure paths were not re-read for this document, `language-semantics.md` section 9). *Trusted*: the runtime's `ei_buf_*`.

**I2 (index validity).** A reference's indices were in range when it was bound, and a live reference's place still
denotes an in-range element of a live buffer.

*Argument.* At the binding the checker emits `S_CHECK` for every index of the place (`new_ref`); a failed check traps (S1
is defined). Afterwards the only events that can change a length or free an element on `r`'s path are `resize`,
`store` of a prefix, and `drop` (`swap` changes neither a length nor frees an element; its other effect is CB1). A `resize` or `store` of a prefix of `r`'s path is
`invalidates(r, w)` (the path beyond the prefix goes through a List element, Box or payload, which is exactly when
length or identity can change) and is **E0308** while `r` is live. `drop` of the root happens at the end of the
root's scope, which is not before the end of `r`'s scope because `r`'s place is rooted at a variable *in scope* when `r`
is declared (`ref_init`; C8.6 choice 2: only places rooted at a variable in scope are references) and scopes nest.
The index `i` itself cannot change under `r`: the evaluated index operand is a value, not the variable it came from
(tested by hand with `let o = xs[i]; i = 1`).

**I3 (no write behind a reader's back; S9).** While a read-only reference `r` is live, the cells it names are unchanged
and no event moves a buffer on its path without `r`'s cached address being updated.

*Argument by cases on the event `e` and `r ∈ L(e)`.*

1. `e` writes a cell on `r`'s path or at `r`'s place, or a prefix: `overlaps(r, e)` holds (one path is a prefix of the
   other, indices equal). If `e` frees or replaces memory `r` points into, `invalidates` holds and it is E0308; otherwise
   `overlaps` and `r` is read-only and it is E0308 ("would see the new value"). A mutable alias is exempt from the second
   half only; it is a place-reference, so it sees the new value by design and cannot dangle (I2).
2. `e` is disjoint from `r` (different root, or different field/payload at the first differing step). Then `e`'s cells
   are not on `r`'s path. If `e` and `r` share a root they may still share a *buffer* on their paths, as in
   `h.items[1]` and `h.count` when `h` is a record with its own Drop (one shared buffer for its fields). By the unshare
   law `e` may move that buffer. `refresh_needed(r, e)` holds exactly when the two paths share a heap step before they
   first differ (and `e` is not a prefix of `r`'s heap path, that is case 1); `strip_notes` then inserts a re-`S_ADDR` of
   `r` after `e`, so the cached address is `addr(r)` again. Only live references are refreshed.
3. `e` is `inout(p)` from a call: the callee's writes are a `store`/`resize` of `p` or of sub-places of `p`, and the
   checker notes `p` itself, so cases 1 and 2 apply to `p` as a prefix of whatever the callee does (if `p` overlaps `r`,
   E0308 or refresh; if not, nothing the callee does can reach `r`: I4).
4. `e` is a `clone`/`share`: increments only, so no address or cell changes.
5. `e` is `swap`. At 0.8.0 this case was not covered (CB1, section 5): the analysis skipped `swap` because it "frees
   and resizes nothing", but by the unshare law it moves the buffers on its path. Since 0.8.1 `swap` is a noted write
   (`W_SWAP`): every live pointer `r` with `invalidates(r, e)`, that is every pointer into the swapped List, is set
   again after it. A `swap` writes cells `r` may name (the element now at `r`'s index is another one); that is
   allowed by design (C8.49: a reference is its place) and is a change of value, not of validity.
6. `e` is `alias(p)` (0.10.2). It writes no cell and moves, by the unshare law, buffers on `p`'s path. Every live
   pointer `r` that goes through a buffer of `p`'s path before the two part (`shares_heap`) is set again after it.
7. `e` is a statement that may *share* a buffer (`retains`) while a pointer alias `a` is live: after it `a` is set
   again with its path made unique, which is an `alias` event, and the live read-only pointers that share a buffer
   with `a` are set again after `a` (I6).

Conclusion: I3 holds for every event **that is noted**. Two classes of event were not, at 0.10.2 before #273: a write
through a `dyn` method with `inout self` (CB4; now noted as `W_INOUT` and unshared like a static call), and a write
in a `match` guard to the place the arm's bindings refer to (the bindings were not live across the guard; now they
are). A write by a later operand of an expression to a place an earlier operand has loaded is not an I3 matter (the
loaded value is not a reference): I4 and CB3.

**I4 (exclusivity; S7).** During a call, no `inout` borrow overlaps another borrow of the same call, and no other path
to a borrowed place exists in the callee.

*Argument.* (a) Overlap between two `inout` borrows of one call, or between an `inout` borrow and a read of a place
argument or the receiver of the same call: `bor_overlap` over `Bor` = root variable plus the field names below it up to
the first element, so `xs[0]` and `xs[1]` overlap, and `s.a`/`s.b` do not (two places with different first differing
field are different memory, also in a record with its own Drop: the first `inout` makes the buffer unique and the
second finds it unique, C901). (b) *No other path in the callee:* values hold no references (S6, E0302: `inout` is not a
type), a closure captures a snapshot (a clone) or, by reference, only for a call that has finished when the closure dies
(section 4.1), and shared mutable state is reachable only through handles whose scoped access is checked at run time
(`Ref`) or by a lock (`Mutex`). So a callee's only view of the caller's `p` is the parameter.
*Exemption and its limit.* The checker does not report a read of `p` by an argument that is a call, an operator or a
value form (`evaluated_first`), reasoning that such an argument is evaluated to a new owned value *before* the `inout`
access begins. That is correct for what the argument itself reads. It is **not** correct for a place read by an
*earlier* position of the same call (the receiver, or a preceding place argument), because that earlier read is already
a loaded value, a buffer pointer without a count, when the later call runs. See CB2, section 5.

*The snapshot rule (0.8.1, narrowed in 0.9.0 and 0.10.2).* For a declared call and a constructor the earlier read is
made a counted copy when a later argument can write the same variable (`language-semantics.md` section 5 has the exact
test). *Argument that the narrowed test suffices, for the forms that have it.* Let `t` be a loaded value of variable
`x`'s place, naming buffer `B`. (1) `B` is freed or moved only by an event on a place rooted at `x`: an event on
another holder of `B` unshares first and leaves `B` with `x` (CoW-1), and `x`'s scope does not end inside the
expression. (2) Between the load and the call, only the later arguments run. Code in them reaches a place rooted at
`x` only syntactically: as an `inout` place or a method receiver rooted at `x` or at a reference (a reference may name
part of `x`), in an assignment, or in a closure or value form; all of these make `later_may_write` true. A function
called with values only cannot reach `x` (I4 b). (3) So when `later_may_write` is false no event on `x` happens before
the call, and `t` is valid when the callee starts; during the call `x` is not written unless it is also passed
`inout`, which is E0301 for a place read. When it is true, `t` is a counted copy and (1) keeps it alive.
Step (1) is CoW-1; a write that skips the unshare breaks it (CB4 did, until #273). Step (2) is a claim about every syntax node
kind `later_may_write` does not list; it was checked by reading the function, not by enumeration. One hole in it was
found at #273: `call_decl` asked `later_may_write` only when a later argument was *itself* a call, method call,
operator, cast or `?` (`call_arg_after`), so `f(xs[1], (0, wreck(inout xs)))`, with the call inside a tuple, a List
literal, an index, a field or an interpolated string, took no snapshot. `call_arg_after` now also looks inside
those (`wraps_call`).

*The rule outside declared calls (CB3, fixed by #273, C8.116).* Until #273 the rule was implemented in `call_decl` and
the constructor path only, and every other expression that loads an operand and then evaluates another had the CB2
defect unchanged. Now each of them asks `expr_writes(later operands, root of the earlier operand)`, a recursive walk
of the later operands' syntax, and takes the snapshot when it says yes: receivers of builtin, language-trait and
by-value `dyn` methods (`recv_read`), arguments of builtin and `dyn` methods and of fn-value calls, the fn value
itself (`before_args`), elements of tuple, List and array literals (`before_elems`), the left operand of a binary
operator on an owning type. The argument is the one above with `expr_writes` for `later_may_write`. What is
different: (a) `expr_writes` treats a kind of node it does not know as a write, so a new syntax form errs on the
side of the copy; (b) a closure literal is not a write, because its body runs after the operands are evaluated (inside the
callee, over the snapshot or the value) and cannot write a captured variable (E0303, section 4.1); (c) a builtin
method that only reads its receiver is not a write of the receiver's variable, and no builtin method of a handle
(`Ref`, `Mutex`, `Chan`, `Task`) is: they write the cell, and no place expression reaches into a cell; (d) a
reference as the later operand's place counts only when the place it names is rooted at the earlier operand's
variable (`place_may_write`, from the reference's recorded place), where `method_may_write` takes every reference
to count. (d) leans on the same fact as step (2): only a write *to that variable* frees or moves its buffers. For a
handle receiver the checker orders instead of copying: when an argument can write the handle's variable, the handle
is read after the arguments. **Not argued:** that the list of forms is complete. It was made by reading every
function of `check.ei` that reads an operand before evaluating another; section 6, point 2.

**I6 (a pointer alias's path is unique when it is written through; 0.10.2, C8.113).** While a mutable alias `a` that is a
pointer is live, every buffer on its path has count 1 at every use of `a`.

*Argument.* (a) At the binding the path is made unique (`S_ADDR` with `b = 1` runs the unshare of the place before
taking the address). (b) A count on a buffer `B` of the path rises only by a `clone`/`share` of a value that holds
`B`, and such a value is reachable only from `a`'s root variable while `B` is unique. A clone is an `S_CLONE` or
happens inside code that a statement runs: a call, a fn-value or `dyn` call, a builtin that may copy, `print`,
`[x; n]`, `yield`, a comparison of non-scalars (which may run a user's `Eq`). Those are the statements `retains`
lists, and after each the checker sets every live pointer alias again with `b = 1`. (c) So between two uses of `a`
either no listed statement ran and the path is still unique, or one ran and the path was made unique again before the
next statement. A use of `a` inside such a statement is the remaining case: `a` passed `inout` to a call that also
receives a value sharing `B`. That value was cloned by an earlier statement (arguments are evaluated first), after
which `a` was set again, so the callee's copy holds the old buffer and `a` the new one. (d) Writes through `a` unshare
the buffers below the pointer themselves, as any store does. (e) Other pointers into the same buffers are kept right
by I3 cases 6 and 7.

*What this rests on.* That `retains` lists every statement that can clone a value reachable from the root: argued in
`docs/compiler.md` C8.113 and by reading `retains`; the exceptions it makes (`len`, `is_empty`, `push`, `push_str`,
`push_byte`, `byte`) clone nothing of their receiver (`push` takes a value that an earlier `S_CLONE` produced). That
liveness is right (attack point 4 of section 6). Not modelled in `proofs/`. Tested by `tests/run/alias_pointer.ei`
under the sanitizers and by the hand trials listed in `language-semantics.md` section 4.

**I5 (writes need write access; S8).** Every store, resize or `inout` borrow has a root that is a `let mut`, an `inout`
parameter or a mutable alias; an alias's root is writable.

*Argument.* `check_assignable` is applied to every assignment target, mutating method receiver and `inout` argument and
refuses otherwise (E0303); `let mut x = place` of a read-only root is E0307. A closure's captured variables are read-only
(E0303), so a closure never gains write access to the enclosing function's places (the `inout` parameter of a closure is
a new place the closure is *given*). The scalar exception (`let mut x = scalar_place` of a read-only root) is a copy,
not an alias, so no write access flows back. Enumerated by tests `tests/safety/fail/s8_*`, `e0303_*`, `e0307_*`.

## 4. The three questions of the issue

### 4.1 Closure capture by reference

*Rule* (C8.53, `language-semantics.md` section 8): a closure literal written directly as the argument of `map`,
`filter`, `fold`, `for_each`, `any`, `all`, `Ref.read`/`update`, `Mutex.update` or `Task.catch` captures each variable it
uses by address; every other closure captures a snapshot.

*Claim.* This is sound: a by-reference capture never reads a slot that has been freed, moved, or changed in a way the
program has not accounted for.

*Argument.* (1) The closure value is created as the call's argument and dies when the call returns: it is a literal
argument of a builtin, so it cannot be bound, returned or stored (the checker sets `noesc` only for a lambda literal in
`closure_arg`'s argument position). (2) While the call runs, the *captured variables* are not written by the closure
(E0303) and not by anything else on this thread, because the call's other operands were evaluated before it and the
caller's frame is suspended in the call. The one thing a combinator itself writes is its own result list (`map`,
`filter`, `fold`'s accumulator), which the closure cannot name. (3) A captured *pointer-reference* stays valid for the
same reason: no event on its path happens while the closure runs (an `inout` parameter of the closure writes the
`Ref`'s or `Mutex`'s contents, which are not on any variable's path; if they share a buffer with a variable by CoW the
write unshares the cell's side, leaving the variable's buffer in place). (4) A captured reference counts as a *use*
where the closure is created, so the protection rule keeps it alive up to the call. (5) By-reference environments are
skipped by the environment's drop, clone and own glue (the slot is one word that is not owned).

*Run-time side conditions.* `Ref.update` inside `Ref.read` of the same cell traps (the access state), so a closure that
re-enters its own `Ref` cannot write what it is reading; a closure given to `Task.catch` that traps leaves the frames it
abandons undropped (a leak), and cannot have written a captured variable.

*Where it would break:* a combinator whose closure argument is evaluated *after* the receiver is read and *can write
the receiver's variable* (the receiver is loaded first: CB2 at 0.8.0, and CB3 at 0.10.2 for the builtin
combinators, where the receiver is a snapshot since #273); a new combinator that runs its closure after the call
returns. Add a test for every new `closure_arg` caller. `Mutex.modify` (0.10.0) is a new caller: its closure runs
under the lock before `modify` returns, like `update`'s; `tests/safety/crossing.sh` checks that its generated code
owns the value and the result, and no test of this document's kind was added for its captures. A generator's body
makes no by-reference capture at all.

*Verdict.* The capture rule is sound. The ordering rule around the call had a hole (CB3, closed by #273), which was not about capture.

### 4.2 Read-only references through heap memory

*Rule* (C8.54): a read-only reference whose path goes through a List element, Box or Drop-record field is a pointer,
refreshed after each noted write that shares a buffer with its path.

*Claim.* While live, a pointer-reference points at `addr(r)`.

*Argument.* This is I3 case 2: the cached address can become wrong only when a buffer on `r`'s path is moved or freed.
Buffers are moved only by the unshare law (a write along a path that goes through them while `n > 1`), and freed only when
`n` reaches 0. For a buffer `B` on `r`'s path, `r`'s root owns a handle to it, so `n(B) ≥ 1` while the root's slot is
unchanged; the root's slot changes only by events on a prefix of `r`'s path, which are E0308 (I3.1). Hence `B` is not freed
while `r` is live. `B` is *moved* only by an event whose path goes through `B`: that event is either an `invalidates`
(E0308), an `overlaps` (E0308) or a disjoint write that shares `B`, which is the refreshed case. Two different roots
sharing `B` by CoW (`ys = xs.copy()`) do not change this: an unshare by `ys` leaves `B` with `xs`; an unshare by `xs`
(a noted write) refreshes `r`.

*Hole.* The only event that unshares without being noted is `swap` (CB1). With `xs` and `ys` sharing `B`, a pointer
`o = xs[0]`, `xs.swap(0, 1)` moves `xs` to `B'` while `o` still points into `B`; when `ys` then releases `B`, `o` dangles.
Mutable aliases do not have this problem: they are re-derived places.

*Verdict.* Sound for every noted write; unsound at 0.8.0 because of `swap` (CB1). The C8.49 argument "a reference
is its place" holds only for place-references. The fix made in 0.8.1 notes `swap` as a write of its own kind that
sets the pointers into the List again and reports no error (a `swap` under a live reference stays legal). At 0.10.2
another case of this kind was the `dyn` method with `inout self` (CB4): a write that was not noted and did
not even unshare, so it moved nothing and instead changed a buffer that another holder still saw. Since #273 it is
an `inout` write of the place like a static method's.

### 4.3 A `let` of a mutable variable aliasing it

Three forms, by the type of the place:

- `let r = x` with `x` a `let mut` of a **scalar** type: `r` is a copy (#183, C900). There is nothing to alias, and
  later writes to `x` do not show through `r`. (This closed the long-standing "a `let` sees a later write" surprise; it
  is also what makes `let start = i; i += 1` mean what it says.)
- `let r = x` with `x` of a **non-scalar** type: `r` is a read-only reference. A later write to `x` (assignment, `push`,
  `inout`, ...) while `r` is live is E0308 (`overlaps`, or `invalidates` if it frees what `r` points into). The write may
  not be a different *element* either: indices compare equal, so `let o = xs[i]` then `xs[j].f = v` is E0308 whatever `i`
  and `j` are (the documented cost, C900 "Cost").
- `let mut a = x` is a mutable alias: `a` and `x` are two names for one place, each use re-derives it from the root, each
  write through `a` is noted at `x`'s place. Both always see the same value, so there is no stale view; and the aliased
  root must be writable (E0307), so no write access appears. Passing `inout a` and `inout x`, or `inout a` and a read of
  `x`, is E0301 because an alias counts as the variable it aliases (`canon`, `bor_of`). An alias of an alias is rooted at
  the original variable.

*Argument that this is sound.* Until 0.10.1 every mutable alias was a place-reference, and that is still so for an
alias that stays inside its variable's own storage: I2 and I3 give it a valid, current
address at each use, with `invalidates` applying to it in full (resizing the container or replacing a prefix while it is
live is E0308), and each write through the alias un-shares along the path *first*, so it
never writes into a buffer another holder sees. A closure that captures an alias captures a snapshot of the aliased value
(or its address, in a by-reference position, with the same arguments as 4.1).

Since 0.10.2 an alias whose path goes through heap memory is a pointer (C8.113). The first version of this document
recorded why that had not been built: "a buffer shared again later would make a stale pointer write into data another
variable sees". The answer of C8.113 is I6: the path is made unique again after every statement that could have
shared it, so at each write through the pointer no other holder sees the buffers above it. Validity of the address is
I3 (cases 2, 5, 6, 7), with `invalidates` applying in full as before.

*Verdict.* Sound for place aliases as before. For pointer aliases, sound if I6 holds; I6 is argued and tested, not
proved, and it is the newest and least-exercised rule in this document. A reviewer should start there (section 6,
point 1).

## 5. Soundness bugs found while writing and re-checking this

CB1 and CB2 reproduce with the 0.8.0 toolchain (the repository's `main` at d365bbe is the same compiler) and are fixed;
CB3 and CB4, further down, reproduced with the 0.10.2 development compiler and are fixed by #273. Each of the first two is accepted
by `eider check`; each runs with a use after free that `valgrind` reports as an invalid read of memory freed by
`realloc`/`free` inside the program. Severity under `soundness-policy.md`: **S0** (memory corruption reachable from safe
code without a trap). No compiler change was made; the minimal programs are given so they can be filed and turned into
`tests/safety/fail/` cases once the rules are fixed.

### CB1: `List.swap` is not a write for the protection rule

**Fixed in 0.8.1 (#250):** `swap` is noted as a write that refreshes the pointer references into its receiver (`W_SWAP` in `check.ei`) without invalidating them; run test `tests/safety/run/s9_swap_shared_list.ei`. What follows is the finding as made at 0.8.0.

```eider
type P = { a: i64, s: String }

fn main() uses io {
    let mut xs: List[P] = List.new()
    xs.push(P(1, String.from("zero")))
    xs.push(P(2, String.from("one")))
    let mut ys = xs.copy()   // xs and ys share one buffer B
    let o = xs[0]            // a pointer into B
    xs.swap(0, 1)            // unshares xs (xs moves to B'); o still points into B; swap is not noted
    ys = List.new()          // releases B: o now dangles
    print(o.a)
    print(o.s)               // reads freed memory (crashes, or garbage)
}
```

With `print(ys.len())` instead of `ys = List.new()` it prints `1`, `zero`: `o` keeps the *old* element, not the element now
at `xs[0]`, which also contradicts C8.6 ("a reference is its place"). Cause: `note_writes` returns early for
`B_LIST_SWAP` (`check.ei`, "swap moves elements without freeing or resizing anything"), and `refresh_needed` is only run
for noted writes (`check_write`); C8.54 introduced pointer references after C8.49 chose not to note `swap`. Suggested
direction (not applied): note `swap` as a `W_INOUT` write of its receiver. Test to add: the program above under
`tests/safety/fail/` expecting E0308.

### CB2: a later call argument that takes `inout` of a place read earlier in the same call

**Fixed in 0.8.1 (#251) for calls of declared functions and methods and for constructors; the other forms named below (the combinators, a method receiver of a builtin type) were CB3, fixed by #273:** a place argument, and a non-`inout` receiver, read before a later argument that is a call, operator, cast, `?` or value form is a snapshot (`snap_read`, the mechanism already used for value forms); run test `tests/safety/run/s9_earlier_read_later_inout.ei`. What follows is the finding as made at 0.8.0.

```eider
fn grow(inout xs: List[String]) -> usize {
    let mut i: i64 = 0
    while i < 2000 { xs.push(String.from("grown-and-longer")); i += 1 }
    0
}

fn total(xs: List[String], k: usize) -> usize {
    let mut n: usize = k
    for s in xs { n += s.len() }
    n
}

fn main() uses io {
    let mut xs: List[String] = List.new()
    xs.push(String.from("aaaa"))
    xs.push(String.from("bbbbbb"))
    print(total(xs, grow(inout xs)))   // accepted; reads xs's old buffer after push reallocated it
}
```

The same happens with a method receiver (`xs.total(grow(inout xs))` for an `impl` on `List[String]`) and with the List
combinators, whose receiver is read before a closure argument that is a call is evaluated:
`xs.map(mk(inout xs))` with `fn mk(inout xs: List[String]) -> fn(String) -> usize` that pushes and returns a closure
iterates the freed buffer (`r[0]` printed `8243108416984984932`). Cause: `evaluated_first` exempts an argument that is a
call from the E0301 read check (`call_decl`, `call_value`, and no check at all in `combinator`/`fold_list`, which read
the receiver with `recv_op` before `closure_arg`), on the reasoning that it is evaluated before the `inout` access; but
the *earlier* place read is a loaded value (a buffer pointer, no count) that the later `inout` argument can free or
reallocate (`ei_buf_grow` via `push`). Suggested direction (not applied): snapshot (`take`, a count increment) every
earlier owning place read of a call when a later argument contains an `inout` argument on an overlapping borrow; or reject
it with E0301 as for a direct `inout` argument. The scalar case is fine (a scalar is copied by `snap_read`).

### CB3: an operand read before a later operand of the same expression, outside declared calls (found at 0.10.2, fixed by #273)

**Fixed (#273, C8.116):** every form of the table below takes a snapshot of the earlier operand when a later operand
can write its variable, or (a handle receiver) reads the handle after the arguments; section 3, I4. Each program
below now prints the value the earlier operand had when it was read (`r.set(f(inout r))` sets the `Ref` that `f`
put into `r`: 100). Tests: `tests/safety/run/s7_operand_snapshot_builtin.ei`, `s7_operand_snapshot_handles.ei`,
`s7_operand_snapshot_calls.ei`, `s7_operand_snapshot_literals.ei` (the same files are in `tests/run/` as
`operand_snapshot_*.ei`). What follows is the finding as made.

Found while re-checking section 3 (I4) against `check.ei` at 0.10.2. The 0.8.1 fix of CB2 put the snapshot into
`call_decl` and the constructor path. Every other expression form that reads one operand and then evaluates another
still hands on a loaded value. Each program below is accepted by `eiderc check`; the results are from the 0.10.2
development compiler on x86-64 Linux. Severity under `soundness-policy.md`: **S0**. Not a regression of 0.10.2:
`heap_method`, `dyn_method` and `call_value` read their receiver or arguments the same way in the 0.8.2 sources.

```eider
fn wreck(inout xs: List[String]) -> String {
    xs = List.new()
    String.from("x")
}

fn main() uses io {
    let mut xs: List[String] = List.new()
    xs.push(String.from("first-string-is-long-enough-to-be-on-the-heap"))
    xs.push(String.from("second-string-is-long-enough-to-be-on-the-heap"))
    print(xs.contains(wreck(inout xs)))   // accepted; segmentation fault
}
```

The same shape with the other forms (one file each, with a control that binds the argument first and runs correctly):

| Form | Example | Observed |
|---|---|---|
| builtin method, read-only receiver | `xs.contains(f(inout xs))`, `xs.slice(f(inout xs), 2)`, `xs.get(..)`, `m.contains(..)`, `m.get(..)` | segmentation fault |
| `fold`'s initial value, a combinator's closure that is not a literal | `xs.fold(grow(inout xs), \|a, s\| a + s.len())`, `xs.map(mk(inout xs))` | `11936128518282608790` with `MALLOC_PERTURB_=165`, 150 without (expected 2); 0 for `map` (expected 46) |
| `String.byte`, `String.slice` | `s.byte(f(inout s))` | 0 (expected 116), then "slice not on a character boundary" |
| a `Ref` as receiver | `r.set(f(inout r))` where `f` replaces `r` | a `Ref` access trap read from the freed cell |
| a `dyn` value as receiver | `d.grow(f(inout d))` where `f` replaces `d` | a number that differs from run to run |
| a call through a fn value | `g(xs[1], wreck(inout xs))` with `g: fn(String, usize) -> usize` | segmentation fault; the same call by the function's name is correct |
| tuple, List and array literals | `(xs[1], wreck(inout xs))`, `List[xs[1], f(inout xs)]` | segmentation fault |
| comparison | `xs[0] == f(inout xs)` | segmentation fault |

Cause: `heap_method`, `combinator`, `fold_list`, the `Ref` and `Mutex` methods and `dyn_method` call `recv_op` (a read
with no count) and then `eval_args`; `call_value` pushes `v.op` for each argument as it is evaluated; `list_lit`
takes a snapshot only when a later element is a value form; the literals and the binary operator read their left
operand first. None of them asks `later_may_write`, and E0301 does not apply because the later operand is a call
(`evaluated_first`). Suggested direction (not applied): one helper that every operand list goes through, which
applies the test `call_decl` already applies, so that a new expression form cannot be added without it; or evaluate
the receiver after the arguments where the language allows it. Tests to add: the files above under
`tests/safety/run/` with the expected value of the earlier read. (What #273 did: three helpers, `recv_read`,
`before_args` and `before_elems`, over one test, `expr_writes`; the receiver after the arguments for handles only.
A new expression form can still be added without them.)

### CB4: a `dyn` method with `inout self` writes in place without copy-on-write and is not a noted write (found at 0.10.2, fixed by #273)

**Fixed (#273, C8.116):** `dyn_method` passes the place for an `inout self` method, `S_DYNCALL` is noted as an
`inout` write, and the backend checks and unshares the place before the call. The program below is now rejected
with E0308 at `shapes[0].scale(3)` (the reference `d` is used after it); without `d` it prints 2 for the copy. An
argument that reads the receiver (`d.merge(d)`) is E0301. Tests: `tests/safety/run/s9_dyn_inout_self.ei`,
`tests/safety/fail/s9_dyn_inout_self_while_a_reference_is_used.ei`,
`tests/safety/fail/s7_dyn_inout_self_read_as_an_argument.ei`. What follows is the finding as made.

Found while checking which IR statements `emit` hands to `note_writes` (section 6, point 1): `S_DYNCALL` is not among
them, and `dyn_method` passes the receiver as a value it has read, so the backend never unshares the place that holds
the `dyn`.

```eider
trait Shape {
    fn area(self) -> i64
    fn scale(inout self, k: i64)
}

type Rect = { w: i64, h: i64 }

impl Shape for Rect {
    fn area(self) -> i64 { self.w * self.h }
    fn scale(inout self, k: i64) { self.w = self.w * k }
}

fn main() uses io {
    let mut shapes: List[dyn Shape] = List.new()
    shapes.push(Rect(1, 2))
    let keep = shapes.copy()
    let d = shapes[0]        // a read-only reference
    shapes[0].scale(3)       // accepted: no E0308, and `shapes` is not un-shared
    print(keep[0].area())    // 6: the copy changed (expected 2)
    print(d.area())          // 6: the reference saw the write (the rule says E0308)
}
```

Three rules fail at once: CoW-1 (a write reaches a buffer another holder sees), S9 (a live read-only reference sees
a write), and the first step of the snapshot argument in I4. The third makes it a use after free: in the second
reproduction a method `label(self)` passes `self.tag` and then `poke(self.all)`, where `all` is a `Ref` to a List
whose buffer is shared with the List `self` was reached through; `poke` renames the same boxed value in place, which
frees the tag's buffer, and the callee reads it (a segmentation fault with a 2.8 MB tag; with `keep.swap(0, 0)`
first, which un-shares the List, the program is correct). Severity: **S0** for that program; the plain value change
would be S2 on its own. Not a regression of 0.10.2 (`dyn_method` is the same in the 0.8.2 sources). Suggested direction
(not applied): pass the receiver of an `inout self` `dyn` call as a place, so that the store path's `uniqs` runs
(the place's buffers, then the box) and `note_writes` sees an `inout` write.

The programs of CB3 and CB4 went into `tests/safety/run/` and `tests/safety/fail/` with the fixes, as the programs of
CB1 and CB2 did.

### Found with CB3 and CB4 (#273), all fixed in the same change

- **A guard that writes the place its arm's bindings refer to.** `match o { Some(s) if clear(inout o) => use(s) ... }`
  was accepted: the guard's bindings were declared in a scope of their own and the arm's body bound them again, so
  for the liveness pass no reference was live across the guard's write. The body then read the payload of a value
  the guard had replaced (observed: a length of 0 read through the stale binding; with `xs[1]` as scrutinee and a
  guard that assigns `xs[1]`, the binding showed the new value). Now a use of each reference binding is noted after
  the guard, and the write is E0308. Tests: `tests/safety/fail/s9_guard_frees_the_payload_its_arm_binds.ei`,
  `tests/checks/fail/e0308_guard_writes_scrutinee.ei`.
- **The `inout` place of a call through a fn value.** The backend emitted the bounds checks and the unsharing of
  argument places for `S_CALL` only: `g(inout xs[5000000])` with `g: fn(inout i64)` wrote outside the List
  (observed: a segmentation fault). `S_CALLV` and `S_DYNCALL` now get them. Test: `tests/run/fn_value_inout_bounds.ei`.
- **A later argument of a declared call that holds its call inside another form** (section 3, I4, step 2):
  `f(xs[1], (0, wreck(inout xs)))`, also with a List literal, `ks[wreck(inout xs)]`, `mk(inout xs).k` and
  `"{wreck(inout xs)}"`, and a receiver with such an argument. Observed: segmentation faults. Test:
  `tests/run/operand_snapshot_calls.ei`.
- Of the CB3 kind and not in its table: the arguments of a builtin method among themselves
  (`m.insert(xs[1], f(inout xs))`, `fold`'s initial value against its closure argument, `List.filled`), the
  arguments of a `dyn` method, a fn value read from a variable or a field that an argument replaces, `Mutex` and
  `Chan` receivers, the `eq` method and `<` on an owning type.

## 6. What a reviewer should attack first

In order of where this argument is thinnest:

0. **`retains` and I6 (new in 0.10.2).** The proof obligation is "every statement that can clone a value reachable
   from a variable is in `retains`". Enumerate every `S_*` and `B_*` of `ir.ei` against it, and the glue each may run
   (a user's `Drop`, `Copy`, `Eq`, `Hash`, `Show`). Then the windows: a statement that both shares a buffer and writes
   through a pointer alias; a pointer alias captured by reference in a closure that shares its root; an alias bound in
   one loop iteration and a share on the back edge.
1. **Events not classified by `note_writes`.** The proof obligation is "every IR statement that can unshare or write is
   noted". Enumerate every `S_*` and `B_*` of `ir.ei` and show each is a `store`, `resize`, `inout`, `clone`, a pure read, or
   noted elsewhere. `swap` was the one found at 0.8.0 and `S_DYNCALL` with `inout self` at 0.10.2 (CB4, fixed); the
   enumeration has still not been done in full (`S_MOVE`, `S_ADDR`, `B_LIST_SLICE`, `B_LIST_FILLED`,
   `B_BOX_*`, map builtins, `show`, string builders, anything in `llvm.ei` that calls `uniq_call` on a receiver).
2. **Evaluation order inside one expression.** Every point where an expression loads a place (receiver, argument, closure environment)
   before a later sub-expression runs code. Tried at 0.10.2: `call_decl` and constructors held; `call_value`,
   `combinator`, `fold_list`, `heap_method`, the `Ref` and `dyn` receivers, tuple, List and array literals and `==`
   did not (CB3). Tried at #273, each with a program whose later operand frees the earlier one's variable: every
   form of CB3 (fixed); `trait_method` through a bound (held: it goes through `call_decl`); `Mutex` and `Chan`
   methods (did not hold, fixed; `Task.join` takes no argument); the ordering operators and `eq` on owning types,
   a user's `Eq` included (did not hold, fixed; there is no arithmetic on user types); `Box.set` (held: a write of
   the place, located at the call); a `match` guard that writes (did not hold, fixed with E0308); a record literal
   and an interpolated string (held); an index expression and an assignment target (held: the index and the value
   are evaluated first, a bounds trap); a tuple as scrutinee or result, nested literals and nested calls (covered
   by the literal and call rules); `while let` with a write in the body (E0308). **Still not done:** deriving the
   list of forms from the grammar instead of from reading `check.ei`; reflected calls `x.[m](...)` (they take the
   snapshot whenever an argument is a `comptime for`; read, not tried with a freeing argument); range expressions
   (their operands are scalars); generators' bodies (the same checker functions, not tried separately).
3. **`refresh_needed` and `path`.** Is the `heap` flag right for every step kind (a record with a `Drop` impl, a Box, a
   tuple, an array of Lists, nested enums)? Is `rs[i].kind == ws[i].kind` the right sharing test when the two paths
   diverge through different fields of one shared record buffer?
4. **Liveness.** `lv_block`/`lv_loop`: labeled `break`/`continue`, `?`, `defer`/`errdefer` expansion, `match` arms with
   guards, closures that capture a reference (the use is at creation, not at the call), generic bodies checked per instance
   (E0308 reported once per write: could an instance's error be missed?).
5. **`scalar_copy` and the E0301 two-phase exemption.** An enum without payload that has a `Drop` impl; a `str` (a pointer
   to NUL-terminated text with no owner) passed while its source `String` is written; `snap_read` applied to a value that
   `owns`.
6. **The by-reference capture sites.** Every caller of `closure_arg` and the `noesc` flag: a closure that is run *after*
   its call returns, a combinator that stores the closure, a trait method wrongly given the hint, a nested closure that
   captures a by-reference variable and is itself spawned (it reads through the pointer when it is cloned).
7. **Contained traps.** A trap abandons frames without dropping (a leak by design): can one abandon a frame in the middle
   of a `Ref.update` so that the cell's state stays "updated" while a by-reference closure's captured place is gone, or leave
   a pointer-reference to a buffer a later cleanup frees?
8. **Seams to the trusted base.** `ei_str_unique` / `ei_buf_*` behaviour when `n > 1` and a write happens through two
   paths of the same call; `Ref` access state under a trap; `own_` glue meeting a `Ref` hidden in a fn value.

## 7. What the proofs cover

| Step of the argument | Machine-checked | Paper only |
|---|---|---|
| I1 counts for one thread, in-place write only when count is 1 | Stage 2 (`Inv`, `step_refines`, `write_in_place_sole`, `release_keeps_bound`) | that frames drop on every exit path; `?`/`match` unwind |
| I2/I3 for a place-reference that is re-derived at each use: a write to a non-overlapping place leaves a read-only reference unchanged; the rule `accepted` implies the references read what they read at the binding | Stage 3 (`read_write_ne`, `protection`, `protection_rejects_overlap`) | that the checker's `overlaps`/`invalidates` implement the model's `overlap`; liveness (`protect`) |
| I3 for **pointer** references (C8.54): cached address, refresh after a write that moves a buffer | nothing (the models have no addresses and no buffer moves under references) | section 3 I3 cases 2, 5, 6, 7, section 4.2; **CB1 showed the argument had a hole; CB4 showed it had another (both fixed)** |
| I4 two `inout` borrows commute and are independent when disjoint, rejected when overlapping | Stage 4 part (`write_comm`, `call2_order`, `call2_exclusive`, `call2_checked`) | `Bor` by field path (C901); the evaluated-first exemption; the snapshot rule and `later_may_write`; **CB2 showed a hole, CB3 showed it was closed for two expression forms only; #273 closes it for the forms found by reading the checker, with no proof that the list is complete** |
| I5 an alias writes the original | Stage 3/4 (`alias_is_set`, `alias_writes_original`), for an alias that is a re-derived place | `check_assignable`, E0307 |
| I6 a pointer alias's path is unique when written through (C8.113) | nothing: the Stage 4 alias is a place, and no stage has a count under a reference | section 3 I6, section 4.3 |
| 4.1 closures by reference | nothing (closures are not in stages 1 to 5; Stage 5 mentions spawn captures as crossing points) | section 4.1 |
| S11 no buffer reachable from two threads, given a complete list of crossing points | Stage 5 (`disjoint_run`, `no_race`, `unsafe_send_breaks_disjoint`) | completeness of the list: tested under TSan (`s11_crossing_points.ei`) and by the generated `own_` glue; argued in `memory-safety.md` |

All four defects of section 5 are in the *gap between the proved model and the checker*: the model has no pointers,
no evaluation order inside an expression and no `dyn`, and the defects live there. That is the case for extending the
model (a store with addresses, `swap`, and a call with an ordered argument list) as the next proof step, and for making
the corpus carry the programs above. The proofs were not extended for 0.10.2: `proofs/` is as it was at 0.8.1 (Lean
was not available where this version was written, and no proof is committed that was not built).

## 8. Status at 0.10.2: argued, tested, open

**Argued in this document and machine-checked for a model:** counts and copy-on-write for one thread (I1, Stage 2);
the protection rule for references that are re-derived places (I2, I3, Stage 3); two `inout` borrows, and an alias
that is a place (I4 a, I5, Stage 4); thread crossing given a complete list of crossing points (Stage 5).

**Argued here only (paper):** pointer references and their refresh (I3 cases 2, 5, 6, 7); the uniqueness invariant of
pointer aliases (I6); the argument snapshot rule, its narrowed test and its extension to the other expression
forms (I4, C8.116); closure capture by reference (4.1);
liveness; drops on every exit path (the `?` path and loop exits were read, the others not).

**Only tested:** that the checker implements the relations the model states (`tests/safety`, `tests/checks`,
`compiler/tests/check`, the sanitizer fuzzing of accepted programs); that `retains` is complete
(`tests/run/alias_pointer.ei`); that the list of crossing points is complete (`tests/safety/crossing.sh`, TSan);
generators (their transform was not read for this document); the std types added since 0.8.1 (`RwLock`, `Once`,
`Pool` and `Atomic` on the handles of `language-semantics.md` section 7; `BTreeMap` as ordinary safe code).

**Known false at 0.10.2 before #273, fixed by it:** I4 for every expression form in the CB3 table; CoW-1, S9 and with them I3 and I4 for a
`dyn` method with `inout self` (CB4); I3 for a guard that writes its arm's scrutinee. No program is known today that
the checker accepts and that uses freed memory. That is a statement about what was tried, not a proof: the operand
rule (I4) is applied form by form and tested form by form.

**Open:** the enumerations of section 6 points 0 to 2; a model with addresses, evaluation order and closures (#187);
an outside review (#195); a proof that the checker implements the model (#246).
