# A soundness argument for the reference and aliasing rules

Status: **written argument, first version, not yet reviewed by anyone who did not write the rules** (#188, part of #246).
It argues that a program the checker accepts cannot reach undefined behaviour through references, aliasing, closures,
`inout` calls or copy-on-write, in the safe subset (no `unsafe`, no package granted `ffi`). It is written to be attacked:
section 6 lists what a reviewer should try first, and section 5 records two places where the argument *failed* while it
was being written. Those were real defects in the checker (soundness bugs, #250 and #251, handled under
`soundness-policy.md`): the claim of `memory-safety.md` did **not** hold at 0.8.0 for the accepted programs of
section 5. Both are fixed in 0.8.1; the argument below describes the rules as they were found, and each section 5 entry
says what was changed.

It depends on `language-semantics.md` for what the rules are, and on `formal-model.md` and `proofs/` for what is
machine-checked. Rule IDs S1..S13 are those of `memory-safety.md`.

## 1. What is argued, and what is not

**Argued here:** S5 (drops), S6 to S10 (references, `inout`, writes, the protection rule, closures), the part of S1 that
depends on references (a reference's place still denotes a live, in-range element), and the interplay of those with
copy-on-write buffers. S11 (threads) is argued in section 4 only as far as the references and closures are concerned.

**Not argued here** (trusted, see `memory-safety.md` "The trusted base"): the backend (`llvm.ei`, clang/lld) lowering
each IR statement as specified; the C core (`core/eider_rt.c`) implementing `ei_buf_*`, `ei_str_unique` and the
Ref state check as specified; the comptime interpreter; `unsafe` and `ffi`.

**Method.** Section 2 fixes a small model of the store and the checker's analysis. Section 3 states five invariants and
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
- `swap(p, i, j)`.
- `drop(x)`: the end of a variable's scope, which releases the handle it owns.
- `clone`/`share`: increments `n(B)`; never moves or frees.

**The unshare law (CoW-1).** Each event of the first four kinds on a place `p` first *unshares along `p`'s path*: for each
buffer `B` on the path from the root to the written cell, if `n(B) > 1`, a copy `B'` replaces `B` in the owner's
handle, `n(B) -= 1`, `n(B') = 1`. So an event changes (a) the cells it writes, (b) the *identity* (address) of the
buffers on its path, and nothing else that is reachable only from other handles. A buffer is freed only when `n(B)`
reaches zero, by `drop`, by overwriting or removing its last owning handle, or by `clear`/`truncate`/`remove*` of the
cells that hold handles to it.

**References.** A reference `r` is `(root, steps)` with the indices already evaluated and bounds-checked at the binding.
A *place-reference* is re-derived from the root at every use; a *pointer-reference* (read-only, path through heap) caches
`addr(r)` in a local and is correct as long as the cached address equals `addr(r)`.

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
5. `e` is `swap`. **This case is not covered: see CB1, section 5.** The analysis skips `swap` because it "frees and
   resizes nothing", but by the unshare law it moves the buffers on its path, and a pointer-reference into one of them is
   then stale.

Conclusion: I3 holds for every event except `swap`, and for the argument of CB2 (I4 below), at 0.8.0.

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
the receiver's variable* (CB2: the receiver is loaded first); a new combinator that runs its closure after the call
returns. Add a test for every new `closure_arg` caller.

*Verdict.* The capture rule is sound. The ordering rule around the call has a hole (CB2), which is not about capture.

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

*Verdict.* Sound for every noted write; unsound at 0.8.0 because of `swap` (CB1). The fix that preserves the rule is to
note `swap` like any other write of its receiver place (it overlaps every reference into the List, so it becomes E0308 for
a live reference, and the `S_ADDR` refresh covers the rest); the C8.49 argument "a reference is its place" holds only for
place-references.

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

*Argument that this is sound.* A mutable alias is a place-reference (not a pointer), so I2 and I3 give it a valid, current
address at each use, with `invalidates` applying to it in full (resizing the container or replacing a prefix while it is
live is E0308). An alias plus a CoW-shared buffer: each write through the alias un-shares along the path *first*, so it
never writes into a buffer another holder sees. A closure that captures an alias captures a snapshot of the aliased value
(or its address, in a by-reference position, with the same arguments as 4.1).

*Verdict.* Sound. The pointer variant for mutable aliases was deliberately not built (C8.54 "Not done"): a buffer shared
again later would make a stale pointer write into data another variable sees.

## 5. Candidate soundness bugs found while writing this

Both reproduce with the 0.8.0 toolchain (the repository's `main` at d365bbe is the same compiler). Each is accepted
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

**Fixed in 0.8.1 (#251):** a place argument, and a non-`inout` receiver, read before a later argument that is a call, operator, cast, `?` or value form is a snapshot (`snap_read`, the mechanism already used for value forms); run test `tests/safety/run/s9_earlier_read_later_inout.ei`. What follows is the finding as made at 0.8.0.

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

## 6. What a reviewer should attack first

In order of where this argument is thinnest:

1. **Events not classified by `note_writes`.** The proof obligation is "every IR statement that can unshare or write is
   noted". Enumerate every `S_*` and `B_*` of `ir.ei` and show each is a `store`, `resize`, `inout`, `clone`, a pure read, or
   noted elsewhere. `swap` was the one found; look for others (`S_MOVE`, `S_ADDR`, `B_LIST_SLICE`, `B_LIST_FILLED`,
   `B_BOX_*`, map builtins, `show`, string builders, anything in `llvm.ei` that calls `uniq_call` on a receiver).
2. **Evaluation order inside one call.** Every point where a call loads a place (receiver, argument, closure environment)
   before a later sub-expression runs code: `call_decl`, `call_value`, `trait_method`, `combinator`, `fold_list`, `heap_method`
   (every builtin method with a read-only receiver and an argument), `Ref`/`Mutex`/`Chan` methods, operators with calls on
   both sides, string interpolation, struct and tuple constructors, array and List literals.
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
| I3 for **pointer** references (C8.54): cached address, refresh after a write that moves a buffer | nothing (the models have no addresses and no buffer moves under references) | section 3 I3 case 2, section 4.2; **CB1 shows the argument has a hole** |
| I4 two `inout` borrows commute and are independent when disjoint, rejected when overlapping | Stage 4 part (`write_comm`, `call2_order`, `call2_exclusive`, `call2_checked`) | `Bor` by field path (C901); the evaluated-first exemption; **CB2 shows the argument has a hole** |
| I5 an alias writes the original | Stage 3/4 (`alias_is_set`, `alias_writes_original`) | `check_assignable`, E0307 |
| 4.1 closures by reference | nothing (closures are not in stages 1 to 5; Stage 5 mentions spawn captures as crossing points) | section 4.1 |
| S11 no buffer reachable from two threads, given a complete list of crossing points | Stage 5 (`disjoint_run`, `no_race`, `unsafe_send_breaks_disjoint`) | completeness of the list: tested under TSan (`s11_crossing_points.ei`) and by the generated `own_` glue; argued in `memory-safety.md` |

The two defects of section 5 are both in the *gap between the proved model and the checker*: the model has no pointers and
no evaluation order inside a call, and both defects live there. That is the case for extending the model (a store with
addresses, `swap`, and a call with an ordered argument list) as the next proof step, and for making the corpus carry the
two programs above.
