# Language semantics: ownership, references, closures and drops

Status: **specification, first version** (#187, part of #246). It says exactly what the checker accepts and what the
accepted programs mean for values, places, references, `inout`, closures and drops, so that the claim of
`memory-safety.md` can be checked against something sharper than the charter (`memory-model.md`). It does not
replace the charter (the *why*) or `docs/compiler.md` (the *history*: C8.1, C8.6, C8.7, C8.53, C8.54 and the decisions
C763, C764, C900 to C902); it states the result.

How to read it:

- A statement is grounded in the code at 0.8.0 (`compiler/check.ei`, `lower.ei`, `llvm.ei`, `core/eider_rt.c`) and in
  the tests named with it. Where this file and the code disagree, **the code is what ships** and the difference is a
  bug in one of the two: say so in an issue.
- **[unconfirmed]** marks a statement taken from another document and not re-checked against the code while writing
  this one.
- **[gap]** marks a place where the code does not do what the rule says. Those are collected in "Known gaps" and
  argued in `soundness-argument.md`.
- Rule IDs `S1`..`S13` are those of `memory-safety.md`; error codes are the compiler's.

## 1. Values and places

**Values.** Every Eider value is a value: binding, passing, storing or returning one never lets two names change the
same thing behind each other's back, except through the handles of section 7 (`Ref`, `Mutex`, `Chan`, `Task`).

**Owning types.** A type *owns heap memory* (`owns`, `check.ei`) when it is a `String`, `List`, `Map`, `Box`, a fn
value (closure), a `dyn`, a handle (`Task`, `Mutex`, `Chan`), a `Ref`, an array or tuple of such, a record or enum with
such a part, or a record with its own `Drop` impl (it lives in a shared buffer, C8.4). Everything else (integers,
floats, `bool`, `str`, `()`, enums without payload, records and tuples of those) owns nothing and is copied bitwise.

**Buffers and copy-on-write.** The heap part of an owning value is a *buffer* with a reference count (`core/eider_rt.c`
"Shared buffers"; `ei_buf_*`). Copying an owning value (`x.copy()`, passing it to an owning position, storing it,
returning it, capturing it) increments the count: this is `take` / `S_CLONE` in the checker. The first write to a
buffer whose count is greater than one makes a real copy first and the writer then owns the copy (`ei_str_unique`,
`uniq_`; C8.1). Consequences used below:

- **(CoW-1)** *A write to a place whose path goes through a shared buffer moves that buffer.* The writer's variable
  now points at a new buffer; the old one stays with the other holders.
- **(CoW-2)** Counts are non-atomic. A value is made deeply unique (`own_` glue) before it is handed to another
  thread (S11, section 9).

**Places.** A *place* is a path from a root variable: a variable, a field `p.f`, an element `p[i]` of a List or array,
an enum payload (variant and field), or a Box's contents (`P_LOCAL`, `P_FIELD`, `P_INDEX`, `P_PAYLOAD`, `P_DEREF` in
`ir.ei`). A place is syntactic: a field or element of a *fresh* value (`f().x`, `make()[0]`) is not a place, it is a
fresh value (C8.6 choice 2). Map values are never places (`get` returns a value), and a Box's contents are reached only
through methods, so nothing refers into a Map or a Box (C8.6 choice 9).

**Scalars.** `scalar_copy(ty)` (`check.ei`) is true for integers, floats, `bool`, `str`, `()` and enums none of whose
variants has fields and that have no own `Drop`. These are copied, never named, wherever a place is bound (section 2).
Tests: `compiler/tests/run/scalar_copy.ei`, `tests/safety/pass/s9_a_scalar_let_is_a_copy.ei`.

## 2. Bindings

Every binding is initialised where it is declared; there is no declaration without a value (S4: E0001, `let x: i32`
expects `=`; `tests/safety/fail/s4_declaration_without_value.ei`).

| Form | Initialiser | Meaning |
|---|---|---|
| `let x = e` | a *place* rooted at a variable in scope, non-scalar | `x` is a **read-only reference** to that place (section 3) |
| `let x = e` | a place of a scalar type | `x` is a **copy** (`S_READ`); later writes to the place do not show through (#183, C900) |
| `let x = e` | anything else (call, literal, constructor, operator, `if`/`match`/block) | `x` **owns** a fresh value |
| `let mut x = place` | non-scalar place whose root variable is writable | `x` is a **mutable alias** of the place (section 4) |
| `let mut x = place` | place of a scalar type | `x` is an ordinary mutable copy, **no E0307** even for a read-only root |
| `let mut x = place` | non-scalar place whose root is read-only | **E0307**: an alias cannot add write access; fix `.copy()`; checking continues as if `x` owned a copy |
| `let mut x = fresh` | anything else | an ordinary mutable local owning the value |

Source: `stmt` (`ast.SLet`), `let_ref`, `scalar_copy`, `alias_error` in `check.ei`.

Patterns (`let (a, b) = e`, `match`, `if let`, `let ... else`) follow the same table per binding: a scrutinee that is a
place gives references into it (`mut x` gives an alias; a scalar part read-only is a copy), a fresh scrutinee gives
owned bindings (`let_pat`, `bind_arm`). `let mut (a, b)` does not exist: write `let (mut a, mut b)`.

A name is declared once per scope: redeclaring is **E0305** (shadowing in an inner scope is a new binding). Assigning
to a `let`, a parameter or a captured variable is **E0303**; so is `take`/`replace` on a read-only place
(`check_assignable`). `var` is a syntax error (E0001, 0.7.5, C897).

`x.copy()` (the `Copy` trait) returns a value that shares nothing with `x` semantically: for owning types it is a
count increment and CoW-1 separates the two at the first write.

## 3. References

**A reference is its place.** `let o = orders[i]` evaluates every index of the place once, at the binding, and
bounds-checks it there (`S_CHECK`; `compiler/tests/run/traps.ei` traps a reference that is never read). Every later use
of `o` reads *the place as it is at that use*. A reference has no storage and no drop (C8.6).

**Read-only references through heap memory are pointers (C8.54).** If the place's path goes through a buffer owned by a
List element, a Box, or a record with its own `Drop` (`ptr_path`: a step with `heap` that is not a payload), the
reference is a C pointer held in an `L_REF` local, set by `S_ADDR` at the binding and set again by the checker after
every noted write that may have moved a buffer on its path (`refresh_needed`, `strip_notes`). References that stay
inside the variable's own storage (a field of a local, an array element, an enum payload) and *all* mutable aliases are
re-derived places, not pointers.

**Escapes are values.** Returning a reference, storing it in a field or collection, capturing it in a closure that
outlives the call, or sending it to a thread clones what it names (`take`, a count increment). `inout` is not a type: it
cannot be a field, result or type argument (S6: **E0302**, `parse.ei`; `tests/safety/fail/s6_inout_as_*`). There are no
lifetimes because no reference can outlive its scope.

**Liveness.** A reference is *live* from its binding to its last use on any path (`protect`, `lv_block`, `lv_loop` in
`check.ei`): a backward pass over each function that has references, both branches of an `if`, loops to a fixed point,
`break`/`continue`/`return`/panic cut paths. Uses include: reading it, a closure that captures it (a use where the
closure is made), `for x in r` (where the loop starts), and the arms of a `match` on a place that use its bindings. A
`defer` body is expanded at each exit, so its uses are on the paths it runs on (tried by hand while writing this file,
not a repository test yet: a reference used in a `defer` after `xs.clear()` is E0308).

## 4. The protection rule (S9, E0308) and mutable aliases (S8, E0307)

The checker notes in the IR every reference binding (`N_DEF`), use (`N_USE`) and *write* (`N_WRITE`), and `protect`
checks each write against the references live after it.

**What is a write.** `note_writes`: a store to a place (`S_STORE`, `W_ASSIGN`: assignment, compound assignment,
`take`/`replace`), a resizing builtin on a place (`W_RESIZE`: `push`, `pop`, `insert`, `remove`, `truncate`, `extend`,
`remove_range`, `clear`, `Map.insert`/`remove`, `push_str`, `append`, `push_byte`, `pad`, number formatting into a
String), and every other place argument of a call, method or fn-value call (`W_INOUT`: an `inout` argument or `inout
self`, `show`). Writes are noted only while a reference is in scope, and never for temporaries. **[gap]** `swap` is
deliberately not noted (see "Known gaps").

**Relations between places.** With paths compared step by step, *any two indices equal* (`orders[i]` and `orders[j]`
conflict whatever `i`, `j` are), fields equal by field index, payload steps by variant and field:

- `invalidates(r, w)`: same root, `w`'s path is a prefix of `r`'s, and some step of `r` beyond that prefix goes through
  heap memory (a List element, a Box, a field of a record with its own `Drop`) or an enum payload.
- `overlaps(r, w)`: same root and one path is a prefix of the other.

**The rule.** For a noted write `w` and the references live after it:

1. If `invalidates(r, w)` for a live `r` (read-only *or* mutable alias): **E0308**, "can't call `push` on `orders` while
   `o` refers into it" (or "can't assign to", "can't pass `x` as `inout`").
2. Else, if `overlaps(r, w)` for a live **read-only** `r`: **E0308**, "can't assign to `p.name` while `n` refers to
   `p.name`" (the reference would see the new value; 0.7.7, #183). Mutable aliases are exempt from this half: they are
   meant to see writes to their place.
3. Else the write is allowed. For every live *pointer* reference `r` for which the write goes through a buffer on `r`'s
   path (`refresh_needed`), the checker inserts a re-`S_ADDR` of `r` after the write, oldest reference first.

Each error has the fix "`.copy()` after the reference's initialiser" (none for a type without `Copy`, nor inside a
generic body). The E0308s come after all other diagnostics, in source order per function, once per write.

Allowed while references into a place are live: writes to disjoint places (another variable, another field, a
different *non-overlapping* path), any write after the last use, a write on a path that never reaches a use.

Tests: `tests/safety/fail/s9_*`, `tests/checks/fail/e0308_*`, `compiler/tests/check/fail/e0308_*` (about 35),
`tests/run/ref_pointer.ei` (pointer references and refresh, run under the sanitizers).

**Mutable aliases (S8).** `let mut x = place` (and `mut x` in a pattern) makes `x` a re-derived place with the index
evaluations done once at the binding. Writing `x` writes the place; writing the place is seen through `x`. A write
through an alias is noted at *the aliased place* (`local_place` returns the alias's place), so every rule above applies to
it as to a write of the place itself. The alias's root variable must be writable (a `let mut`, an `inout` parameter,
another alias): that is what E0307 enforces, so an alias never adds write access. A mutable alias is *not* a pointer:
each write through it re-derives the place and un-shares the buffer on the path first (C8.54 "Not done").

**Writability (S8, E0303).** A place may be written (assigned, mutated by a method, passed `inout`) when its root is a
`let mut` variable, an `inout` parameter or a mutable alias (`check_assignable`, `writable`). Parameters are read-only.
A closure cannot write a variable it captures (E0303 with the help "a closure can't change a variable it captures; use
an `inout` parameter, or capture a `Ref[T]`").

## 5. `inout` and exclusivity (S7, E0301, E0304)

A parameter marked `inout` is a mutable reference to the caller's place. The call must say `inout` at the argument
(E0304 both ways, with a fix). A read-only parameter of an owning type is, in the generated code, a reference to the
caller's place (not a copy); of a scalar type it is a value.

**Borrows.** `bor_of`: the root variable and the field names below it up to the first element (`s.a` and `s.b` are
disjoint, `xs[0]` and `xs[1]` overlap, a reference counts as its whole variable, an alias as the variable it aliases).
Two borrows overlap when the root is the same and one field path is a prefix of the other (`bor_overlap`).

**The rules of one call** (`call_decl`, `call_value`, `trait_method`'s `show`):

1. No two `inout` arguments (including an `inout self`) may overlap: **E0301** "borrowed mutably more than once".
2. No *read* argument may overlap an `inout` borrow of the same call: **E0301** "borrowed mutably by another argument of
   this call and can't be read here". A read argument is the place it reads: `reads` collects the places of an
   argument expression. The same applies to a read-only *receiver* that is a place of a non-scalar type.
3. **Exemptions.** An argument that is a call, an operator, or a value form (`if`/`match`/block) is evaluated to a new
   owned value *before* the `inout` access begins and so conflicts with nothing (`evaluated_first`, C8.67, C8.85). A
   place argument of a scalar type is snapshotted into a temporary and is no conflict (two-phase, C902, `snap_read`:
   `p.add(p.x)`, `bump(inout s, s.k)` compile). A full two-phase borrow for non-scalars is deliberately not offered
   (the callee would see both a reference to `p.name` and a pointer to `p`).
4. An `inout` argument is also a *write* for the protection rule (`W_INOUT`): E0308 if a live reference points into or
   at the borrowed place. The callee cannot reach the borrowed place by another path because values hold no
   references (E0302) and closures capture copies or, section 8, by reference only during the call.

**[gap]** Exemption 3, first sentence, is justified for the *argument's own reads* but not for a *place read earlier in
the same call* (an earlier argument or the receiver) when the evaluated-first argument itself takes `inout` of that
place. See "Known gaps", CB2.

Tests: `tests/safety/fail/s7_*`, `tests/checks/fail/e0301_*`, `compiler/tests/check/fail/e0301_*`,
`tests/checks/pass/pass_two_phase_and_fields.ei`, `compiler/tests/run/scalar_copy.ei`.

## 6. Parameters, results, `take` and `replace`

- Parameters are read-only references; `inout` parameters are mutable references; there are no `mut` parameters
  (write `let mut x = x.copy()`: `let mut x = x` is E0307).
- A function returns an owned value; there are no projections (returning a reference into an argument is impossible).
  The returned value is `take`n (cloned unless it is a fresh temporary).
- `x.replace(v)` and `x.take()` (C8.15, `take_replace`): `x` must be a writable *place* (E0303 otherwise); the value
  moves out (`S_MOVE`, no copy) and `v` (or the type's `Default` for `take`; `take` needs `Default`, E0601/E0115)
  moves in (`S_STORE`, a `W_ASSIGN` write of `x` for the protection rule). The argument is evaluated before the move.
  Tests: `compiler/tests/run/take_replace.ei`, `compiler/tests/check/fail/e0308_take_while_referenced.ei`.

## 7. Shared state: `Ref[T]`, `Mutex[T]`, `Chan[T]`, `Task[T]`

These are handles: binding, passing, storing or capturing one shares the object (a count), and `copy()` of a `Ref` or
`Mutex` makes a new object holding a copy of the contents (`Chan`, `Task` have no `Copy`: E0601).

- **`Ref[T]`** (C8.7): `Ref.new(v)`, `r.read(f)` (`f: fn(T) -> R`, on a borrow), `r.update(f)` (`f: fn(inout T) -> R`),
  `r.get()` (a copy), `r.set(v)`. Access is scoped, so nothing the closure is given outlives the call. A cell keeps an
  access state: reads in progress, or "being updated"; overlaps **trap** (`Ref updated while it is being read`, `Ref
  read while it is being updated`, `Ref updated while it is already being updated`; `compiler/tests/run/refs_conflict*.ei`).
  This is the only mechanism that keeps `update`'s `inout T` exclusive; it is a run-time check, not a static one.
  A Ref cannot cross threads: **E0411** (a `Task`, `Mutex` or `Chan` whose `T` holds one, a spawned closure that
  captures one, and, for a fn value that hides it, a trap in the `own_` glue).
- **`Mutex[T]`**: `get`, `set`, `update(f)` with `f: fn(T) -> T` under the lock. Locks are not re-entrant; a trap
  inside a contained task leaves a lock held or poisoned (C903): safe, not tidy (`memory-safety.md`, outside the claim).
- **`Chan[T]`**, `select`, std's layer: values sent are moved or made unique (S11).

## 8. Closures (S10)

A closure literal has an *environment* of the variables it uses (`walk_expr` finds them) and one of two capture modes
(`lambda`, `check.ei`):

- **By reference** (C8.53): when the literal is written *directly as the argument* of a call that runs it before it
  returns: the List combinators `map`, `filter`, `fold`, `for_each`, `any`, `all`, `Ref.read`/`update`,
  `Mutex.update`, `Task.catch` (the callers of `closure_arg`). The environment holds the *address* of each captured
  variable (`ARG_PLACE`; for a captured reference, the place it names), except variables of type `()`. The capture's
  local is `L_CAPREF`; the closure value cannot outlive the call.
- **By snapshot** (every other closure: stored, returned, passed to a function of the program's own, spawned, built in
  a `let`): each captured variable is cloned into the environment at creation (`read` then `take`: a count increment
  for owning types). The body sees that value however the variable changes afterwards.

Both modes: the closure **cannot write a captured variable** (E0303, above), so it can only change state through its
own `inout` parameter (`|inout m|`, allowed exactly where the expected fn type says `inout`: E0304) or through a `Ref`.
A captured reference counts as a use of the reference where the closure is made (`ref_note N_USE`), so the protection
rule sees it; a closure that captures a reference and is then used after a write to the place is E0308
(`tests/safety/fail/s10_closure_captures_a_reference_that_is_written.ei`, `tests/checks/fail/e0308_closure_captures_reference.ei`).
A snapshot closure that holds a pointer reference holds a clone, not the pointer.

`spawn` takes its closure by value (`take`): what it captures goes to the new thread, made deeply unique (`own_`)
before it crosses (S11, E0411 for a Ref).

Tests: `tests/run/closure_ref.ei` (strings, records, lists, a reference, `inout` parameters, nested closures,
`Ref.update`, stored and returned closures still snapshotting), `tests/safety/pass/s10_a_closure_captures_a_snapshot.ei`.

**Order of evaluation of a combinator call [gap].** `check.ei`'s `combinator`, `fold_list` read the receiver
(`recv_op`) before the closure argument is evaluated, and run the closure over that receiver value. Where the closure
argument is a literal, nothing can write the receiver in between. Where it is any other expression (a call), see CB2.

## 9. Drops (S5) and `defer`

Every owned local is registered in the innermost *frame* at its declaration (`register`); a frame ends at the end of its
block, `return`, `break`, `continue`, `?` and a failing `match` arm, and `pop_frame` / `drop_frames_from` / `unwind`
emit an `S_DROP` for every registered local, innermost first, and run its `defer` bodies at the same point (`errdefer`
bodies only on a failing exit, `unwind` with `EX_OK` versus a failure). A value moved out (`take` of a fresh temporary,
`cancel`) is unregistered, so it is dropped exactly once, by its new owner. The drop of a shared buffer runs when the
last holder goes (CoW count reaches zero; a record's own `Drop` runs then, once).

Checked by: the leak legs (`-DEI_RT_COUNT_ALLOCS`: every run test ends with no outstanding allocation), the Stage 2
proof for counts of one thread (`release_keeps_bound`), and the compiler's IR golden tests. **[unconfirmed]** that the
`?` operator and every `match` failure path run `unwind`: taken from S5 in `memory-safety.md` and the leak leg, not
re-read in `check.ei` for this document.

Assignment `x = v` evaluates `v`, `take`s it, drops the old value of the place, then stores (`assign_in`). A trap does
not unwind: the frames it abandons are not dropped (a leak, not a memory error; outside the claim).

## 10. Iteration and `match`

`for x in e` iterates a **snapshot** of `e` taken when the loop starts, for a List, an array, a Map and a type with
`Iter` alike (C303, C8.20): the body may write, push to or clear the sequence it walks; the loop still sees the old
elements once each. Each loop variable owns a copy of its element. `match` on a place binds references into it
(section 2); replacing the scrutinee's variable while a binding is live is E0308 (enum payload).

## 11. Threads (S11), by reference

The checker rejects a `Ref` crossing (E0411); the runtime makes every value deeply unique at each crossing point
(spawn captures and results, `Chan.send`, `Mutex.get/set/update/modify`, task results, the std layer built on them); Stage 5
(`proofs/Eider/Stage5.lean`) proves this sufficient *if the list of crossing points is complete*. The list is
tested (`tests/safety/run/s11_crossing_points.ei`, under TSan) and argued in `soundness-argument.md` section 4.

## 12. Known gaps

Two programs that the checker accepts contain a use after free (found while writing this specification; reproductions
in `soundness-argument.md` section 5, to be filed under the `soundness` label per `soundness-policy.md`). Neither is a
rule of this document being wrong; each is a place where the code is looser than the rule it implements.

- **CB1** (fixed in 0.8.1, #250: swap refreshes pointer references). A write that moves a buffer (`List.swap` on a shared List) is not noted as a write, so a live pointer
  reference into that buffer is not refreshed (C8.49 argued "a reference is its place", true for re-derived places and
  false for the pointers C8.54 introduced later).
- **CB2** (fixed in 0.8.1, #251: the earlier read is a snapshot). A read-only place read earlier in a call (a receiver or an earlier argument) can be reallocated by a later
  argument that is a call taking `inout` of the same variable, because calls are exempt from E0301 (`evaluated_first`)
  and the earlier read is a loaded value (a buffer pointer with no count).

## 13. Index of rule to mechanism

| Rule | Mechanism in this document |
|---|---|
| S1 bounds | place index checks at bindings (`S_CHECK`) and uses; E0503 for constants |
| S4 initialised bindings | section 2 |
| S5 drops | section 9 |
| S6 references stay in scope | section 3 (E0302, escapes are values) |
| S7 `inout` exclusivity | section 5 |
| S8 writes need write access | sections 2, 4 (E0303, E0307) |
| S9 protection rule | section 4 |
| S10 closures | section 8 |
| S11 threads | sections 7, 11 |
