# Language semantics: ownership, references, closures and drops

Status: **specification, second version** (#187, part of #246): the first was written against 0.8.0, this one is
re-checked against 0.10.2. It says exactly what the checker accepts and what the
accepted programs mean for values, places, references, `inout`, closures and drops, so that the claim of
`memory-safety.md` can be checked against something sharper than the charter (`memory-model.md`). It does not
replace the charter (the *why*) or `docs/compiler.md` (the *history*: C8.1, C8.6, C8.7, C8.53, C8.54, C8.107, C8.113,
C8.115 and the decisions C763, C764, C900 to C902, C950); it states the result. The normative form of these
rules, re-checked against 0.10.5, is `docs/site/reference/ownership.md`; its section 7 lists what was found there
(a reference noted as used before a later operand of the same expression, not fixed).

How to read it:

- A statement is grounded in the code at 0.10.2 (`compiler/check.ei`, `lower.ei`, `llvm.ei`, `core/eider_rt.c`) and in
  the tests named with it. Where this file and the code disagree, **the code is what ships** and the difference is a
  bug in one of the two: say so in an issue. The statements that 0.8.1 to 0.10.2 changed were read again in the code
  and tried with the development compiler on x86-64 Linux; the others stand as they were written at 0.8.0. "What
  changed since 0.8.0" at the end lists the first kind.
- **[unconfirmed]** marks a statement taken from another document and not re-checked against the code while writing
  this one.
- **[gap]** marks a place where the code does not do what the rule says. Those are collected in "Known gaps" and
  argued in `soundness-argument.md`. Two of them (CB3, CB4) were found while re-checking this document for 0.10.2;
  they were use-after-free bugs in accepted programs and are fixed (#273, C8.116). "Known gaps" says what was fixed,
  what was tested, and what was only read.
- Rule IDs `S1`..`S13` are those of `memory-safety.md`; error codes are the compiler's.

## 1. Values and places

**Values.** Every Eider value is a value: binding, passing, storing or returning one never lets two names change the
same thing behind each other's back, except through the handles of section 7 (`Ref`, `Mutex`, `Chan`, `Task`).

**Owning types.** A type *owns heap memory* (`owns`, `check.ei`) when it is a `String`, `List`, `Map`, `Box`, a fn
value (closure), a `dyn`, a handle (`Task`, `Mutex`, `Chan`), a `Ref`, an array or tuple of such, a record or enum with
such a part, a record with its own `Drop` impl (it lives in a shared buffer, C8.4), or the state record of a generator
(`is_gen_ty`, C8.112: its fields are known only after its body is checked). Everything else (integers,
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

**References through heap memory are pointers (C8.54, and C8.113 for mutable aliases since 0.10.2).** If the place's
path goes through a buffer owned by a List element, a Box, or a record with its own `Drop` (`ptr_path`: a step with
`heap` that is not a payload), the reference is a C pointer held in an `L_REF` local, set by `S_ADDR` at the binding
(`new_ref`) and set again by the checker after every statement that may have moved a buffer on its path (section 4,
"Keeping pointers right"). This holds for read-only references and for mutable aliases alike; before 0.10.2 a mutable
alias was always a re-derived place. References that stay inside the variable's own storage (a field of a local, an
array element, an enum payload) are re-derived places, not pointers. So is every reference in the body of a generator
(`new_ref` makes no pointer while `c.g.on`: a pointer would not survive the generator's state being copied between
two calls of `next`).

**Escapes are values.** Returning a reference, storing it in a field or collection, capturing it in a closure that
outlives the call, or sending it to a thread clones what it names (`take`, a count increment). `inout` is not a type: it
cannot be a field, result or type argument (S6: **E0302**, `parse.ei`; `tests/safety/fail/s6_inout_as_*`). There are no
lifetimes because no reference can outlive its scope.

**Liveness.** A reference is *live* from its binding to its last use on any path (`protect`, `lv_block`, `lv_loop` in
`check.ei`): a backward pass over each function that has references (since 0.10.2 also over each function that copies
a value at an escape, for the `escape_copy` lint; that part reports no error), both branches of an `if`, loops to a fixed point,
`break`/`continue`/`return`/panic cut paths. Uses include: reading it, a closure that captures it (a use where the
closure is made), `for x in r` (where the loop starts), and the arms of a `match` on a place that use its bindings. A
`defer` body is expanded at each exit, so its uses are on the paths it runs on (tried by hand while writing this file,
not a repository test yet: a reference used in a `defer` after `xs.clear()` is E0308).

## 4. The protection rule (S9, E0308) and mutable aliases (S8, E0307)

The checker notes in the IR every reference binding (`N_DEF`), use (`N_USE`) and *write* (`N_WRITE`), and `protect`
checks each write against the references live after it.

**What is a write.** `note_writes`, called by `emit` for every `S_STORE`, `S_CALL`, `S_CALLV` and `S_BUILTIN`: a
store to a place (`W_ASSIGN`: assignment, compound assignment,
`take`/`replace`), a resizing builtin on a place (`W_RESIZE`: `push`, `pop`, `insert`, `remove`, `truncate`, `extend`,
`remove_range`, `clear`, `Map.insert`/`remove`, `push_str`, `append`, `push_byte`, `pad`, number formatting into a
String), every other place argument of a call, method or fn-value call (`W_INOUT`: an `inout` argument or `inout
self`, `show`), `List.swap` (`W_SWAP`, since 0.8.1: it frees and resizes nothing, so it is never an error, but it may
move the List's buffer), and the binding of a mutable alias that is a pointer (`W_ALIAS`, since 0.10.2, noted by
`new_ref`: making the alias's path unique may move buffers). Since 0.10.2 writes are noted in every function body
(`c.rf.any` is set where a body starts; before, only while a reference was in scope), and never for temporaries. A
write through a pointer alias is recorded as a write of the place the alias names, with the alias in `WriteInfo.via`
(`write_note`, `subst_ref_root`).

**A `dyn` method with `inout self` is a write of the place it is called on** (CB4, fixed by #273, C8.116). It was
not: `dyn_method` passed the receiver as a value it had read, `S_DYNCALL` was not handed to `note_writes`, and the
backend called the method on the boxed value without making the place that holds the `dyn` unique. Now `dyn_method`
passes the place (as a static method with `inout self` does), `emit` notes the write (`W_INOUT`), and the backend
bounds-checks the place, makes its path unique and calls the method through it (`dyn_call` in `llvm.ei`). So
`shapes[0].scale(3)` while a read-only reference to `shapes[0]` is used later is E0308, a copy that shares a buffer
with `shapes` keeps its value, and an argument that reads the receiver's place is E0301 (section 5, rule 2). Tests:
`tests/run/dyn_inout_self.ei`, `tests/checks/fail/e0308_dyn_inout_self_while_referenced.ei`,
`tests/checks/fail/e0301_dyn_inout_self_and_read.ei`.

**A guard is inside the life of its arm's bindings** (#273, C8.116). The bindings of a `match` arm on a place are
references into it; a guard that writes that place (`Some(s) if clear(inout o) => use(s)`) was accepted, because
the body binds the references again after the guard, and the body then read a payload the guard had freed or
replaced. `guard_cond` now notes a use of each reference binding after the guard, so such a write is E0308 like a
write in the arm's body. Tests: `tests/checks/fail/e0308_guard_writes_scrutinee.ei`,
`tests/checks/fail/e0308_guard_frees_payload.ei`.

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
3. Else the write is allowed, and the pointers it may have moved are set again (next paragraph).

`W_SWAP` and `W_ALIAS` writes skip steps 1 and 2. Neither frees an element. A `swap` changes which element a
reference's place holds, which is allowed by design (C8.49: a reference is its place); an alias's binding changes no
value.

**Keeping pointers right** (`check_write`, `share_note`, `strip_notes`). A pointer reference is correct while it holds
the address its place has now. The checker inserts a new `S_ADDR` for a live pointer `r` after:

- a noted write `w` of kind assign, resize or `inout` that goes through a buffer on `r`'s path before the two paths
  part (`refresh_needed`), because copy-on-write along `w`'s path may have moved that buffer. When `w` is made through
  a pointer alias `a`, only the pointers whose place `a`'s place is a prefix of (`path_prefix`) are set again, and
  never `a` itself: the buffers on `a`'s own path are unique and do not move;
- a `swap` of a List on `r`'s path (`invalidates(r, w)` is the test used);
- the binding of a pointer alias that goes through a buffer of `r`'s path (`shares_heap`);
- for a **mutable** alias `r`, every statement that may leave a buffer shared (`retains`: `S_CLONE`, a call, a
  fn-value or `dyn` call, `print`, `[x; n]`, `yield`, a comparison of non-scalars, and every builtin except `len`,
  `is_empty`, `push`, `push_str`, `push_byte` and `byte`). After such a statement each live pointer alias is set again
  with its path made unique, and with it each live read-only pointer that shares a buffer with one of them.

Where several pointers are set again after one statement, the mutable aliases come first (each may still un-share a
buffer), then the read-only ones, the oldest first in each group. An `S_ADDR` of a mutable alias carries `b = 1`: the
backend runs the copy-on-write of the place (`uniqs`, the calls a store to the place makes) before it takes the
address (`llvm.ei`, `S_ADDR`).

Each error has the fix "`.copy()` after the reference's initialiser" (none for a type without `Copy`, nor inside a
generic body). The E0308s come after all other diagnostics, in source order per function, once per write.

Allowed while references into a place are live: writes to disjoint places (another variable, another field, a
different *non-overlapping* path), any write after the last use, a write on a path that never reaches a use.

Tests: `tests/safety/fail/s9_*`, `tests/checks/fail/e0308_*`, `compiler/tests/check/fail/e0308_*` (about 35),
`tests/run/ref_pointer.ei` (pointer references and refresh, run under the sanitizers),
`tests/safety/run/s9_swap_shared_list.ei` (`W_SWAP`), `tests/run/alias_pointer.ei` (pointer aliases).

**Mutable aliases (S8).** `let mut x = place` (and `mut x` in a pattern) makes `x` a second name for the place, with
the index evaluations done once at the binding. Writing `x` writes the place; writing the place is seen through `x`. A
write through an alias is noted at *the aliased place*, so every rule above applies to
it as to a write of the place itself. The alias's root variable must be writable (a `let mut`, an `inout` parameter,
another alias): that is what E0307 enforces, so an alias never adds write access.

How the alias reaches its place depends on the path (C8.113, decision C950, since 0.10.2):

- **Inside the variable's own storage** (a field of a local, an array element, an enum payload), or in a generator:
  a re-derived place, as before. Each write through it computes the place again and un-shares the buffers below it.
- **Through heap memory** (a List element, a Box, a field of a record with its own `Drop`): one pointer. It may be
  written through, so the buffers on its path must belong to its variable alone whenever it is used. The invariant
  the checker keeps: *while the alias is live, every buffer on its path is unique, except between a statement that
  may share one and the `S_ADDR` that follows it.* The binding makes the path unique (`S_ADDR` with `b = 1`), and so
  does the `S_ADDR` after each statement that may share a buffer ("Keeping pointers right"). When nothing was shared
  this is one count test per buffer on the path. A write through the alias un-shares only the buffers *below* the
  pointer (`uniqs` stops at the root local, which is the alias's `L_REF`).

What a program can observe is the same in both forms: `tests/run/alias_pointer.ei` (a List shared before the binding
and after it by `.copy()` and by a callee that keeps a copy, a loop with `continue`, an alias of a List field of a
record with its own `Drop` beside an alias of its element and a read-only pointer, a `mut` pattern binding). Tried by
hand for this version and not repository tests: a share through `Ref.set`, through a snapshot closure, through the
hidden copy of a `for` loop, through a user `Eq` impl that stores its operand, and in the condition of a `while`; each
left the copy unchanged by later writes through the alias.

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
   (the callee would see both a reference to `p.name` and a pointer to `p`). What exemption 3 leaves open, an earlier
   read that a later argument writes, is closed by the snapshot rule below (for calls since 0.8.1, for the other
   expression forms since #273).
4. An `inout` argument is also a *write* for the protection rule (`W_INOUT`): E0308 if a live reference points into or
   at the borrowed place. The callee cannot reach the borrowed place by another path because values hold no
   references (E0302) and closures capture copies or, section 8, by reference only during the call.

**The argument snapshot rule** (0.8.1 for #251; narrowed by C8.107 in 0.9.0 and C8.115 in 0.10.2; applied to every
expression form by C8.116, #273). The operands of an expression are evaluated left to right, the receiver first. An operand that is a place holding heap data is read as a buffer
pointer with no count, so a later operand of the same call that writes the variable could free what it points into.
The checker therefore reads the earlier operand as a *snapshot* (`snap_read`: a counted copy, which copy-on-write then
keeps apart from the variable) in these cases:

- **An argument of a declared function or method** (`call_decl`) **and of a record or variant constructor**: when a
  later argument is a value form (`if`, `match`, block: `value_arg_after`), or the argument owns heap memory, a later
  argument is a call, method call, operator, cast or `?` (`call_arg_after`), and that later argument *can write this
  variable* (`later_may_write`).
- **`later_may_write`** scans the syntax nodes of the later arguments. An assignment, a closure, an `if`, `match`,
  block or `unsafe` block always counts. A method call or an `inout` argument counts when its receiver or place is
  rooted at the same variable as the earlier argument, or at a reference (which may name a part of it); a method on
  another variable, on a call's result or on a type's name does not (`own_root`, `method_may_write`). When the earlier
  argument has no variable of its own as root (it reads through a reference, or is not a plain `x`, `x.f`, `x[i]`),
  every later method call and `inout` argument counts. A call that takes only values never counts: it works on its
  own copies.
- **The receiver of a declared method**, when it is read (not `inout self`), owns heap memory and any argument is a
  call, method call, operator, cast, `?` or value form (`args_may_write`; the narrower test is not applied to
  receivers).
- A snapshot `call_decl` takes is dropped when the call returns (`end_snaps`, 0.10.2), not at the end of the block,
  so a later write to the variable finds its buffers unshared.
- **Every other expression form that reads an operand and then evaluates another** (C8.116): the receiver of a
  builtin method of a List, Map or String (the combinators and `fold` included), of a language trait's method
  (`eq`, `show`, ...) and of a `dyn` method that takes `self` by value (`recv_read`); the arguments of a builtin
  method, of a `dyn` method and of a call through a fn value, and the fn value itself (`before_args`); the elements
  of a tuple, List or array literal (`before_elems`; the literal moves the snapshot into its value, where it would
  have copied the element); the left operand of a comparison or other binary operator on a type that owns heap
  memory (`binary0`). The test is `expr_writes`: it walks the later operands' syntax and answers whether one of
  them can write the variable the earlier operand was read from. An `inout` argument or a method call counts when
  its place or receiver is rooted at that variable, or at a reference whose place is in it (`place_may_write`); a
  builtin method that only reads its receiver (`len`, `get`, `contains`, `slice`, ..., and every builtin method of
  a `Ref`, `Mutex`, `Chan` or `Task`, which work on what the handle points to) does not; an `if`, `match` or block,
  an assignment, a reflected call and any kind of node the walk does not know count always; a closure literal does
  not (its body runs later and cannot write a variable it captures, E0303). When the earlier operand has no
  variable of its own as root, every such write of any variable counts. These snapshots are dropped when the
  expression they belong to has been evaluated (`end_operand_snaps`, in `expr`), unless they moved into its value.
- **A handle as receiver** (`Ref`, `Mutex`, `Chan`, `Task` methods): when an argument can write the variable that
  holds the handle, the handle is read *after* the arguments (`handle_first`, `handle_recv`), so the method works on
  the handle the variable holds when the call is made (`r.set(f(inout r))` sets the new `Ref` when `f` replaces
  `r`). Otherwise it is read first, as before.
- In `call_decl` and the constructor path, a later argument that is a tuple, List or array literal, an element or
  field expression or an interpolated string now counts when something inside it can write (`wraps_call`); before
  C8.116 only an argument that was itself a call, method call, operator, cast or `?` did, so
  `f(xs[1], (0, wreck(inout xs)))` read freed memory.
- **Ordering instead of a snapshot.** The index of `xs[i]` is evaluated before the element is read, and the right
  side of `xs[i] = v` before the element is located, so an index or value that shrinks the List gives a bounds
  trap. A record or variant constructor follows the first bullet. An interpolated string appends each part to its
  buffer as it is evaluated. Scalars are read by value.

Why the narrowed test is enough for the forms it covers: a variable's buffer is freed or moved only by a write to that
variable (copy-on-write keeps writes to other holders away from it), and a later argument can write the caller's
variable only by naming it or a reference into it as an `inout` place or method receiver, by assigning, or inside a
closure or value form. A callee cannot reach it by another path (rule 4). The first step leans on copy-on-write;
CB4, where a write skipped it, defeated this rule until #273 (section 4). Tests: `compiler/tests/run/arg_snapshot.ei`,
`tests/run/arg_snapshot_root.ei` (the same variable, a part of it, another variable, a mutable alias),
`tests/safety/run/s9_earlier_read_later_inout.ei`; for C8.116 `tests/run/operand_snapshot_builtin.ei`,
`operand_snapshot_handles.ei`, `operand_snapshot_calls.ei`, `operand_snapshot_literals.ei`,
`operand_index_after_write.ei`, `operand_assign_after_write.ei` (the same programs are in `tests/safety/run/s7_*`).

**What the rule rests on, and what was not enumerated.** Until #273 the rule covered declared calls and
constructors only (CB3): the forms of the fifth bullet read an operand with no count, and with a later operand such
as `wreck(inout xs)` the accepted program read freed memory. The forms now covered were found by reading every
function of `check.ei` that reads an operand (`recv_op`, `expr` of an operand) before evaluating another, and each
has a test. That reading is not a proof that no form is missing: a new expression form that reads a place and then
evaluates another operand must go through `recv_read`, `before_args` or `before_elems`, and nothing in the
compiler forces that. Reflected calls (`x.[m](...)`) with a `comptime for` argument take the snapshot always; they
were read, not tested.

**A call through a fn value checks its `inout` places.** Found with CB3 (#273): the backend ran the bounds checks
and the unsharing of an `inout` argument's place for `S_CALL` only, so `g(inout xs[i])` with `g` a fn value wrote
outside the List for an `i` out of range. `S_CALLV` and `S_DYNCALL` now get the same checks
(`tests/run/fn_value_inout_bounds.ei`).

Tests for rules 1 to 4: `tests/safety/fail/s7_*`, `tests/checks/fail/e0301_*`, `compiler/tests/check/fail/e0301_*`,
`tests/checks/pass/pass_two_phase_and_fields.ei`, `compiler/tests/run/scalar_copy.ei`.

## 6. Parameters, results, `take` and `replace`

- Parameters are read-only references; `inout` parameters are mutable references; there are no `mut` parameters
  (write `let mut x = x.copy()`: `let mut x = x` is E0307).
- A function returns an owned value; there are no projections (returning a reference into an argument is impossible). The compiler may leave out the copy of a builtin `get`'s result where that can't be observed: nothing can write the collection meanwhile, and dropping the value only frees memory (no `Drop` of its own anywhere in it) (C8.119, [projections.md](projections.md)).
  The returned value is `take`n (cloned unless it is a fresh temporary).
- A named function is a fn value of the type its signature gives, `inout` parameters included (`fn(inout T) -> R`,
  0.10.0, `fn_as_value`); an `extern` or `unsafe` function is not a value (E0802, 0.10.2) **[unconfirmed]** for the
  E0802 half: taken from the changelog and decision C948.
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
- **`Mutex[T]`**: `get`, `set`, `update(f)` with `f: fn(T) -> T` under the lock, and since 0.10.0 `modify(f)` with
  `f: fn(inout T) -> R`, which changes the value in place under the lock and returns the closure's result. Locks are
  not re-entrant; a trap
  inside a contained task leaves a lock held or poisoned (C903): safe, not tidy (`memory-safety.md`, outside the claim).
- **`Chan[T]`**, `select`, std's layer: values sent are moved or made unique (S11). `try_recv` and `recv_timeout`
  (0.10.0) receive like `recv`. **[unconfirmed]** beyond their classification in `tests/safety/crossing.sh`.
- **Built from these in std, with no `unsafe`** (std has none; `grep` finds the word only in a comment of `std/fd.ei`):
  `sync.RwLock`, `Once`, `OnceCell`, `Lock`, `task.Pool`, `atomic.Atomic` (a record holding a core cell and a
  `Mutex[Cell]` whose `Drop` frees the cell, C940). Their safety is that of the handles above plus the C core
  functions they call. **[unconfirmed]**: their code was not read for this document.
- **A `Drop` impl may declare `uses ffi`** and nothing else (0.10.2, C949), so a package can release its own C
  resource when the last holder goes. That `drop` is then `ffi` code and outside the claim like any other.

## 8. Closures (S10)

A closure literal has an *environment* of the variables it uses (`walk_expr` finds them) and one of two capture modes
(`lambda`, `check.ei`):

- **By reference** (C8.53): when the literal is written *directly as the argument* of a call that runs it before it
  returns: the List combinators `map`, `filter`, `fold`, `for_each`, `any`, `all`, `Ref.read`/`update`,
  `Mutex.update`, `Mutex.modify` (0.10.0), `Task.catch` (the callers of `closure_arg`; the list was read again at
  0.10.2). The environment holds the *address* of each captured
  variable (`ARG_PLACE`; for a captured reference, the place it names), except variables of type `()`. The capture's
  local is `L_CAPREF`; the closure value cannot outlive the call. In the body of a generator no capture is by
  reference (`lambda`: `!c.g.on`).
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

**Order of evaluation of a combinator call.** `check.ei`'s `combinator`, `fold_list` read the receiver before the
closure argument is evaluated, and run the closure over that receiver value. Where the closure argument is a
literal, nothing can write the receiver in between. Where it is any other expression (a call that takes `inout` of
the receiver's variable), the receiver is a snapshot (`recv_read`, section 5), and so is `fold`'s initial value
when the closure argument can write its variable: the combinator runs over the List as it was when the receiver was
read. This was part of CB3 until #273.

## 9. Drops (S5) and `defer`

Every owned local is registered in the innermost *frame* at its declaration (`register`); a frame ends at the end of its
block, `return`, `break`, `continue`, `?` and a failing `match` arm, and `pop_frame` / `drop_frames_from` / `unwind`
emit an `S_DROP` for every registered local, innermost first, and run its `defer` bodies at the same point (`errdefer`
bodies only on a failing exit, `unwind` with `EX_OK` versus a failure). A value moved out (`take` of a fresh temporary,
`cancel`) is unregistered, so it is dropped exactly once, by its new owner. The drop of a shared buffer runs when the
last holder goes (CoW count reaches zero; a record's own `Drop` runs then, once).

Checked by: the leak legs (`-DEI_RT_COUNT_ALLOCS`: every run test ends with no outstanding allocation), the Stage 2
proof for counts of one thread (`release_keeps_bound`), and the compiler's IR golden tests. Read for this version:
the failing branch of `?` runs `unwind(c, 0, EX_FAIL)` before its `S_RETURN` (`try_op`), and `break`/`continue` drop
the frames they leave (`loop_exit`). **[unconfirmed]** for the other exit forms (`return`, a `let ... else` that
leaves, the end of a closure body): taken from S5 in `memory-safety.md` and the leak leg.

An argument snapshot of a declared call (section 5) is dropped right after the call (`end_snaps`, 0.10.2). The
generator transform (C8.112) keeps each owning local that is alive across a `yield` in an `Option` field of the state
record, so the record's derived drop and copy are those of the values alive in that state **[unconfirmed]**: from
`docs/compiler.md`, the transform was not read.

Assignment `x = v` evaluates `v`, `take`s it, drops the old value of the place, then stores (`assign_in`). A trap does
not unwind: the frames it abandons are not dropped (a leak, not a memory error; outside the claim).

## 10. Iteration and `match`

`for x in e` iterates a **snapshot** of `e` taken when the loop starts, for a List, an array, a Map and a type with
`Iter` alike (C303, C8.20): the body may write, push to or clear the sequence it walks; the loop still sees the old
elements once each. Since 0.10.0 `e` may also be any `std/iter` `Seq`, a generator included; the loop then runs on a
copy of `e` that it owns and calls `next` on it (`for_iter`), as for `Iter`. Each loop variable owns a copy of its element. `match` on a place binds references into it
(section 2); replacing the scrutinee's variable while a binding is live is E0308 (enum payload), in the arm's body
and, since #273, in its guard (section 4).

## 11. Threads (S11), by reference

The checker rejects a `Ref` crossing (E0411); the runtime makes every value deeply unique at each crossing point
(spawn captures and results, `Chan.send`, `Mutex.get/set/update/modify`, task results, the std layer built on them,
which includes `task.spawn_thread` of 0.10.2: a std function over the same `spawn`, C959); Stage 5
(`proofs/Eider/Stage5.lean`) proves this sufficient *if the list of crossing points is complete*. The list is
tested (`tests/safety/run/s11_crossing_points.ei`, under TSan) and argued in `soundness-argument.md` section 4.

## 12. Known gaps

Programs that the checker accepts and that use memory after it was freed. None is a rule of this document being
wrong; each is a place where the code is looser than the rule it implements. CB1 and CB2 were found while writing the
first version and are fixed; CB3 and CB4 were found while re-checking this version against the code and are fixed
by #273 (C8.116). Reproductions of all four are in `soundness-argument.md` section 5. CB3 and CB4 are older than
0.10.2: the code that had them is the same in the 0.8.2 sources (`heap_method`, `dyn_method`, `call_value`).

- **CB1** (fixed in 0.8.1, #250: swap refreshes pointer references). A write that moves a buffer (`List.swap` on a shared List) was not noted as a write, so a live pointer
  reference into that buffer was not refreshed (C8.49 argued "a reference is its place", true for re-derived places and
  false for the pointers C8.54 introduced later).
- **CB2** (fixed in 0.8.1, #251, **for declared calls and constructors**: the earlier read is a snapshot). A read-only place read earlier in a call (a receiver or an earlier argument) can be reallocated by a later
  argument that is a call taking `inout` of the same variable, because calls are exempt from E0301 (`evaluated_first`)
  and the earlier read is a loaded value (a buffer pointer with no count).
- **CB3** (fixed by #273: the snapshot rule in every form listed here, section 5). The same defect as CB2 in every expression form the 0.8.1 fix did not touch: the receiver of a
  builtin method (`contains`, `slice`, `get`, `fold`, the combinators with a closure argument that is not a literal,
  `Map.contains`/`get`, `String.byte`/`slice`), of a `Ref` method and of a `dyn` method; the arguments of a call
  through a fn value; the elements of a tuple, List or array literal; the left operand of a comparison. Section 5.
  Seen with the 0.10.2 development compiler before the fix: segmentation faults, bytes of freed memory printed as
  numbers, and a `Ref` trap read from a freed cell. Found with it and fixed in the same change: the arguments of a
  builtin method among themselves (`m.insert(xs[1], f(inout xs))`, `fold`'s initial value, `List.filled`), the
  arguments of a `dyn` method, a fn value read from a variable that an argument replaces, `Mutex` and `Chan`
  receivers, a later argument of a declared call that holds a call inside a tuple, a literal, an index, a field or an
  interpolated string, and a call through a fn value whose `inout` place was not bounds-checked.
- **CB4** (fixed by #273: the call is a write of the place, section 4). A `dyn` method with `inout self` wrote the boxed value in place without un-sharing the place that
  holds the `dyn` and without being noted as a write. Two values that share a List buffer (a List and its copy) both
  change, which breaks CoW-1 and with it the reasoning of section 5; a read-only reference to the element is not
  protected (no E0308). Section 4. Seen: a copy that changes with the original, and a segmentation fault where a
  method reads `self.tag` while a later argument renames the same value through a `Ref`.
- **A guard that writes its arm's scrutinee** (fixed by #273, section 4). Found while trying the forms the CB3
  report listed as untried: the arm's body read a payload the guard had freed. Now E0308.

**Not a gap, but not proved either.** The snapshot rule is applied form by form (section 5). The forms were found by
reading `check.ei`; the list is not derived from the grammar, so a form may be missing. Tried at #273 and correct
without a change: a trait method called through a bound (it goes through `call_decl`), `Box.set` (a write of the
place), a record literal, an interpolated string, an index expression and an assignment target (ordering, a bounds
trap), `while let` with a write in the body (E0308), a closure that writes what it captures (E0303). Arithmetic
exists for numbers only (there are no operator traits), so the only binary operators on owning types are the
comparisons.

Interpolated strings and `print` were tried with the same shape of program and read the earlier operand correctly;
their code was not read, so that is an observation, not a rule **[unconfirmed]**.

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

## 14. What changed since 0.8.0

The statements of the first version that later releases changed, each re-read in `check.ei` for this version.

| Statement | Was (0.8.0) | Is (0.10.2) | Why |
|---|---|---|---|
| Owning types (section 1) | no generators | a generator's state record owns memory | generators, 0.10.0, C8.112 |
| Mutable aliases (sections 3, 4) | always a re-derived place | a pointer when the path goes through heap memory, with its path kept unique | #157, #1, C8.113, C950 |
| Pointers in generators (section 3) | not applicable | no pointer references and no by-reference captures in a generator's body | C8.112 |
| What is a write (section 4) | noted only while a reference is in scope; `swap` not noted | noted in every body; `swap` is `W_SWAP`; a pointer alias's binding is `W_ALIAS` | #250 (0.8.1), #11 (C8.114), C8.113 |
| Refresh of pointers (section 4) | after a noted write, oldest first | also after a statement that may share a buffer, when a pointer alias is live; mutable aliases first | C8.113 |
| Earlier read, later write in one call (section 5) | a gap (CB2) | a snapshot for declared calls and constructors, taken only when the later argument can write the same variable, dropped when the call returns; the same for builtin, `dyn` and fn-value calls, literals and comparisons, dropped when the expression ends; a handle receiver is read after arguments that can write its variable | #251 (0.8.1), #8 (C8.107), #270 (C8.115), #273 (C8.116) |
| A `dyn` method with `inout self` (section 4) | not a write, no copy-on-write (CB4) | a write of the place: E0308, E0301, unshared first | #273 (C8.116) |
| A guard that writes its arm's scrutinee (section 4) | accepted | E0308 while the arm binds a reference | #273 (C8.116) |
| `Mutex` methods, by-reference capture sites (sections 7, 8) | `update` | `update` and `modify` | #52, C939 |
| fn values (section 6) | a function with `inout` parameters was not a value | it is, with `inout` in its type | #3 (0.10.0) |
| `for` (section 10) | List, array, Map, `Iter` | also any `Seq`, a generator included | #259 |
| `?` unwinds (section 9) | unconfirmed | read in `try_op` | this version |
| `drop` and capabilities (section 7) | no capability on `drop` | `uses ffi` allowed, nothing else | #193, C949 |

Not semantics of this document, noted so that a reader does not look for them here: the capability `sysadmin`
(C951) and per-module grants (#60) are capability rules (`docs/site/reference`), and the `escape_copy` and `ref_cycle`
lints (C8.114) report costs and leaks, which are outside the claim; they share the liveness pass of section 3.
