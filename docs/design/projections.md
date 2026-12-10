# Projections: reading out of a collection without the copy

Status: **part built (0.10.4), part designed for a minor release**. Issue
[#11](https://github.com/klxdev/eider-lang/issues/11), last criterion: "Std accessors (for
example a List element or a Map value) can return a reference". This file says what the
accessors cost, which shapes were weighed, what is built and why it is sound, and what is left.
The implementation is in docs/compiler.md, "C8.119"; the rules it relies on are in
[memory-model.md](memory-model.md) (the protection rule) and
[memory-safety.md](memory-safety.md) (S9).

| Part | State |
|---|---|
| Bindings of a temporary read it in place (`for` variables, patterns over a fresh value) | built (C8.119) |
| A matched `get` of a Map, a List or a Box read in place | built (C8.119) |
| A field, an element or a method without arguments of a `get` | built (C8.119) |
| A Map indexed as a place, `m[k]` | designed below; a minor release |
| `let v = m.get(k)` as a reference | not planned as such: it would reject programs; `m[k]` covers it |
| Functions that return a reference (`unwrap`, user accessors) | designed below; a minor release |

## What the accessors cost (0.10.3)

Measured on records of about 300 bytes with five owned fields (two `String`, two `List[i64]`,
an `Option[String]`), 4096 of them in a List, a Map, a List of Options and a List of Boxes,
read 1.6 million times each; `--release`, 4 shared cores, two runs, nanoseconds per access.
What is copied was read off `eiderc ir` (a `clone` statement is a copy that counts every
buffer the value holds: five counts up here, and five down with the `drop`).

| Form | What 0.10.3 does | 0.10.3 | 0.10.4 |
|---|---|---|---|
| `let x = xs[i]` | a reference to the place (0.10.2): nothing copied | 0 | 0 |
| `xs[i].field`, `f(xs[i])`, `match opts[i]` | reads of a place: nothing copied | 0 to 1 | 0 to 1 |
| `xs[i].copy()` | one copy (asked for) | 61 to 64 | 49 to 50 |
| `let x = xs.get(i)` | one copy, owned by `x` | 60 | 48 |
| `for x in xs` | the snapshot (one count per loop), then one copy per element | 50 to 52 | 0 |
| `m.contains(k)` | a lookup | 14 | 14 |
| `match m.get(k) { Some(v) => ... }` | two copies: `get`'s result, then `v` out of it | 165 to 167 | 18 to 19 |
| `if let Some(v) = m.get(k)` | the same two | 169 to 174 | 19 to 20 |
| `let o = m.get(k)` then `match o` | one copy (`o` is a place, `v` refers into it) | 119 to 128 | 96 to 99 |
| `m.get(k).unwrap().field` | two copies: `get`'s, and `unwrap`'s result | 175 to 178 | 94 to 95 |
| `m.get(k).is_some()` | one copy | 113 to 115 | 33 to 34 |
| `for (k, v) in m` | a List of the entries, then a copy of each entry and of `v` | 211 to 215 | 84 to 90 |
| `for v in m.values()` | a List of the values, then a copy of each | 139 to 141 | 76 to 78 |
| `opts[i].unwrap().field` | one copy (`unwrap` returns a value) | 74 to 76 | 56 |
| `boxes[i].get().field` | one copy of the whole record | 62 to 66 | 1 |
| `boxes[i].get().name.len()` + `xs.get(i).tags.len()` | two copies of whole records | 163 to 165 | 2 |
| `f(boxes[i].get())` + `f(xs.get(i))` | two copies | 134 to 136 | 103 to 107 |
| a user function returning a field of its parameter (`inner(o).id`) | one copy of the field | 71 to 72 | 61 to 62 |
| `m.get(k).unwrap()[0].name.len()` (a Map of Lists) | two counts (the Option, the List) | 42 | 34 to 35 |
| `xs[i].opt.unwrap().len()` | one count (the String) | 16 | 17 to 18 |

Rows that 0.10.4 does not change (`xs[i].copy()`, `xs.get(i)` in a `let`, `opt.unwrap()`, the
user function) still differ by up to a fifth between the two programs: that is the noise of
this measurement, not a gain. One copy and its drop cost 35 to 60 ns here; a deep copy never
happens on a read (copy-on-write), so the cost of a copy is one count per owned buffer, twice.

So in 0.10.3 a List element was already free to read (`xs[i]` is a place), and everything that
went through a method (`get`, `unwrap`, `values`) or through a `for` paid one or two copies of
the whole value, whatever part was used.

## Three shapes

**1. Builtin accessors as place expressions.** `m[k]` would be a place like `xs[i]`: `let v =
m[k]` a reference, `m[k].field` a read, `match m[k]` bindings into the Map. It is the natural
end state for a Map (a missing key traps, as an index out of range does). It is a new form of
the language, and the protection rule has to learn that `insert` and `remove` move what a
reference into the Map names. Making `m.get(k)` itself a place is not possible: it returns an
`Option` that exists nowhere in the Map.

**2. A projection the compiler knows, for an accessor that is consumed at once.** `match
m.get(k) { Some(v) => ... }`, `b.get().name`, `m.get(k).is_some()`: the result of `get` is
used inside one expression or one `match` and nothing else can name it. If nothing that runs
meanwhile can write the collection, the copy can be left out with no change of meaning; if
something can, the copy is made as before. No new syntax, no new error. For no program to
change meaning one more condition is needed: the copy `get` makes also keeps the value alive
to the end of the block, so leaving it out would let a `drop` run earlier (after a `remove`
in the same block, say). So the copy is left out only for types whose drop does nothing but
free memory; a value with a `Drop` of its own anywhere in it is copied exactly as before.

**3. A restricted `ref` return.** `fn unwrap(self) -> ref T`: a function whose result is a
part of one parameter, so that a call is a place expression rooted at its argument. It is the
general form (it covers `unwrap`, `first`, `last` and user accessors), and the largest: syntax,
a rule for the body, a calling convention, and the protection rule across calls.

**Chosen: shape 2 now, shape 1 and then shape 3 in a minor release.** Shape 2 removes the
copies that the measurements show to matter (a matched `get`, a part of a `get`, the loops)
and, with the condition on `Drop` above, can't make a program mean something else, which is
the bar for a patch release. Shapes 1
and 3 add to the language (docs/site/tooling/compatibility.md: a patch release holds fixes and
may add to std and the tools), and both need the protection rule to reject programs, which
only new forms may do.

## What is built: values read in place

A *lent* value is one the generated code reads where it is, without a count, and never drops.
Four rules, all in check.ei.

**A. A read-only binding of a temporary** (`lends`). When the compiler itself holds a value
in a temporary of the enclosing frame (the fresh scrutinee of a `match` or `if let`, the
initializer of a `let` pattern, the List a `for` walks, which is its snapshot or a Map's
entries, the item an iterator returned), a binding that is not `mut` reads its part there. The
temporary is dropped after the binding's scope ends, and no code can name it.

**B. A matched `get`** (`lend_scrutinee`). In `match X.get(k) { ... }` and `if let P =
X.get(k)`, where `X` is a Map, a List or a Box held in a variable (`x`, `x.f`, `x[i]`; not
through a reference or a `Ref`), `get` returns its result without the copy when neither its
arguments nor any guard or arm can write that variable. The bindings then read the value
inside the collection (rule A applies to the lent scrutinee).

**C. A part of a `get`** (`part_read`). `X.get(k).f`, `X.get(k).f[i].g`: when no index on the
way can write a variable, the part is read out of the value where it is. A part that owns
memory is copied at once (that copy is the expression's value); a number is just read.

**D. A method without arguments on a `get`** (`method_call_w`). `X.get(k).is_some()`,
`b.get().total()`, `m.get(k).unwrap()`: the receiver is read in place and passed to the method
as any receiver is (a read-only reference). What the method returns is a value of its own.

Not lent: a `mut` binding (it owns a copy: it will be written); any of this inside a generator
(its locals live between two `next`s as values that own what they hold); the loop variable
over an array (it is read from the loop's own storage).

### When a `drop` can be seen (rules B, C and D)

The copy `get` returns is a temporary of the enclosing block: in 0.10.3 it holds the value
until that block ends, whatever happens to the collection meanwhile. For most types nobody can
tell. For a type with its own `Drop` a program can:

```eider
{
    print(m.get(1).unwrap().id)   // 0.10.3: the copy of the entry lives to the end of the block
    m.remove(1)                   // so its `drop` does not run here,
    print("after remove")
}                                 // but here
```

With the value read in place nothing would hold it after the `remove`, and `drop` (which may
close a descriptor, as `fd.Owned` does) would run one statement earlier. So rules B, C and D
apply only when dropping the result of the `get` cannot run code a program observes
(`drop_seen` in check.ei, asked of the result type of the `get` after instantiation). It can
be observed when the type, or anything it holds (fields, payloads of an enum, the elements of
a List, a Map, a Box, an array, a tuple, the arguments of a generic type), is a record or an
enum with a `Drop` impl (std's `fd.Owned`, `fs.Lock`, `atomic.Cell`, `profile.Restore`,
`task.Owner` are such types), a generator, or anything the check does not look into: a
`Task`, a `Chan`, a `Mutex`, a `Ref`, a function value (its captures), a `dyn` value, a type
parameter, a type that is not known. Only numbers, booleans, text, and Lists, Maps, Boxes,
Options, tuples, arrays, records and enums made of these are read in place. For every other
type the `get` makes its copy, registers it in the same frame and drops it at the same point
as 0.10.3: the IR is the same statement for statement (compiler/tests/ir/lend.ei, `with_drop`).

Rule A needs no such condition. Its holder is the temporary itself, which the frame drops
where it always did; the binding that no longer owns a copy was dropped before the temporary,
so it never was the last holder, and no `drop` moves (tests/safety/run/s9_drop_time_of_a_binding.ei
compares the order of every `drop` with 0.10.3, across `break`, `continue`, `return`, `?` and
a trap caught by `Task.catch`).

### What "can write the variable" means (rule B)

The scan (`lend_expr`, `lend_stmt`) walks the guards and the arms, every statement and
expression kind, and answers "may write" for:

- an assignment whose target is a place rooted at the variable, or at any reference or alias
  in scope (a reference may name a part of it), or whose target is no plain place;
- a method call on such a place, unless the method is a builtin that only reads (`len`, `get`,
  `contains`, `keys`, ...): every user method counts, since `inout self` is not looked up;
- an `inout` argument that names such a place, a named-argument or reflected call it can't
  read, and any argument that is itself a write;
- `let mut a = place` or a `mut` pattern binding over such a place: a mutable alias made
  inside the arm, whose later writes the scan would not see;
- any kind of node it does not know (`comptime` forms, anything added later).

Code the scan does not enter cannot write the variable: a function reaches its caller's
variables only through `inout` arguments (there are no mutable globals), and a closure cannot
write a variable it captures (E0303).

## Why it is sound

A lent value is a bitwise read of memory some holder owns. It is sound if, for as long as it
is used, (1) the holder is not written, freed or moved, and (2) nothing is written through the
lent value.

To the rest of the checker a lent value is an operand that is not a registered temporary,
which is exactly what the value read from a place (`xs[i]`, a parameter) is. Every consumer
that takes ownership (a store, a `push`, a constructor, a return, a capture, a send) already
copies such an operand first (`take`), and every read-only use just reads it. So no consumer
had to change: the new part is only the claim that the holder stays as it is. Each case:

| Attempt | Why it fails |
|---|---|
| Write through the binding: `v.tags.push(1)`, `v = ..`, `v.id = 5`, `bump(inout v)`, `v.bump()` with `inout self`, `v.tags.swap(..)`, the same on a `for` variable or a `let` pattern binding | E0303: only a binding that is not `mut` is lent, and it is read-only (tests/safety/fail/s9_write_through_*, s9_assign_to_*, s9_inout_*, s9_swap_*) |
| A mutable alias of the binding: `let mut a = v` | E0307 (s9_mutable_alias_of_a_matched_get) |
| Write through the `get` itself: `b.get().tags.push(1)`, `bb.get().set(..)`, `b.get().id = 5`, `bump(inout b.get())`, `m.get(k).unwrap().insert(..)` | E0303: a call's result is not a place (s9_mutating_method_on_a_get, s9_set_through_a_get, s9_assign_to_a_field_of_a_get, s9_inout_of_a_get, s9_inout_self_on_a_get, s9_insert_through_an_unwrapped_get) |
| Growth or rehash of the Map, growth of the List, in an arm: `m.insert`, `xs.push` | the scan sees a method that is not read-only on the variable: `get` copies, as before (tests/safety/run/s9_matched_get_then_write) |
| Removal, `clear`, `truncate`, `pop`, `take`, `replace`, assignment of the variable, of a field above it, of the element | the same: a write of a place rooted at the variable |
| Through another name: a `let mut` alias made before the `match`; one made inside an arm; an `inout` parameter | a write through any reference in scope counts; making the alias counts; two `inout` parameters can't name one variable (E0301) |
| Through a call: `clear(inout m)`, a user method on `m` | counts as a write |
| The key or the index writes: `m.get(bump(inout m, 1))`, `b.get().l[swapb(inout b)]` | `lend_get` and `lend_chain` refuse; `get` then reads the snapshot the argument rule takes (C8.115), and copies |
| A guard writes | guards are scanned like arms |
| A `defer` writes: one made in the arm; one made before the `match`, run by a `return` in the arm | a `defer` in the arm is scanned like any statement; an earlier one runs after the returned value was copied out of the binding (tests/safety/run/s9_defer_writes_after_a_value_read_in_place) |
| Re-entrancy through a closure: a closure called in the arm, a combinator's closure | a closure cannot write a variable it captures (E0303); it gets a snapshot or a read-only reference |
| The collection is inside a `Ref`: `r.read(|v| match v.get(k) { Some(x) => { r.update(..) .. } })` | `Ref` traps: "Ref updated while it is being read", and inside `update`, "Ref updated while it is already being updated" (tests/safety/run/s9_get_under_ref_and_mutex) |
| The collection is inside a `Mutex`: `mx.update(|v| .. mx.update(..) ..)` | the second lock traps: "cannot lock a mutex" (the same test) |
| Another thread | a value crosses to a thread as a copy made unique (S11), and a lent value is copied first, like any value read from a place (tests/safety/run/s9_value_read_in_place_crosses_to_a_thread); a `Ref` does not cross |
| The value escapes the arm: returned, pushed, stored, captured, sent | every escape of a value that is not a registered temporary copies it (`take`), lent or not: `Some(v) => v` clones (tests/safety/run/s9_binding_reads_a_temporary, s9_method_on_a_get) |
| The method of rule D writes the collection | it has no argument to reach it through, its receiver is not a place (no `inout self`), and a handle it holds is the `Ref` and `Mutex` cases |
| A trap in the arm, caught by `Task.catch` | a lent value is not in any frame: nothing is dropped twice (the test of `Ref` and `Mutex` leaks as 0.10.3 does, less) |
| A type with its own `Drop` (anywhere in the value) | a `get` of it is never lent: the copy is made and dropped where 0.10.3 does, so `drop` runs at the same statement, in the same order (tests/safety/run/s9_drop_time_of_a_get, s9_drop_closes_a_descriptor). A binding of a temporary (rule A) never was the last holder (s9_drop_time_of_a_binding) |
| A `get` inside the index, the argument or a closure of another lent `get`: `xs.get(0).kids[xs.get(1).idx[0]]` | whether a result is lent is a fact recorded for its temporary (`Refs.lent`), not a flag an inner expression can clear, and arming is saved and restored around each use (`lend_arm`, `lend_end`): the outer part is still copied out (s9_get_in_the_index_of_a_get; compiler/tests/ir/lend.ei, `nested_part`) |
| A name declared inside an arm shadows the collection or aliases it | the scan resolves names before the arm declares its own: a name it can't tell from the collection counts as the collection, and making an alias counts as a write, so the answer can only be "copy" too often (s9_names_declared_in_an_arm) |
| A generator suspended while a binding is lent | nothing is lent in a generator |

What rule B does not rely on: the protection rule. A lent `get` raises no E0308 and adds no
reference to the checker's tables. Where a write is possible the program gets the copy it
always got, so the scan only has to be right in one direction (never miss a write), and an
unknown construct is a write.

## For a minor release

### A Map indexed as a place: `m[k]`

```eider
let v = m[k]            // a read-only reference into the Map; traps when k is missing
total += m[k].qty       // a read, nothing copied
m[k].qty += 1           // a write of the value in place (today: get, change, insert)
match m[k] { Order(lines, _) => ... }   // bindings into the Map
```

- **Meaning.** `m[k]` is a place when `m` is one. A missing key is a trap (`key not found`,
  with the file and line, like an index out of range); `get` stays the way to ask. `m[k] = v`
  is not insertion: it writes an existing value (`insert` stays the way to add), so that a
  typo in a key can't add an entry silently.
- **The protection rule.** A reference into `m[k]` is into the Map's table. `insert` and
  `remove` on `m` (and everything that already invalidates: assignment, `clear`) are
  invalidating writes for every reference into `m`, whatever the key, as a List's `push` is
  for its elements. Element keys are not tracked one by one. A write through `m[k]` itself
  (`m[k].qty += 1`) is a plain write: it moves nothing.
- **Lowering.** `P_INDEX` on a Map goes through the lookup the backend already generates for
  `get` (llvm.ei's `get_` glue, which finds the address of the value) in `paddr`; the path of a reference gets a heap step for
  the Map, and the pointer is set again (`S_ADDR`) after writes that may have moved the table,
  as for a List (C8.54). A step below the Map needs nothing new: un-sharing a table copies its
  values shallowly, so what they hold doesn't move.
- **The key.** A reference re-derived after a write needs the key again. The key is evaluated
  once, when the reference is made, into a temporary that lives as long as the reference (a
  String key is a count); in a generator that temporary is part of the frame.
- **Why not in a patch.** It is new syntax (`Maps aren't indexed`, docs/site/reference/expressions.md)
  and it adds E0308 cases. It rejects nothing that compiles today, but it is not a fix.

### `let v = m.get(k)` is not made a reference

Making the `let` of an accessor a reference would reject programs that compile today:

```eider
let v = m.get(k).unwrap()
m.remove(k)             // would become E0308: v is used below
print(v.name)
```

With `m[k]` the program that wants the reference says so (`let v = m[k]`), and the one that
wants a value keeps `get`. So `let v = m.get(k)` stays a value; rule A already makes the
`match` on it free, and the one copy it costs is the price of being allowed to write `m`.

### Functions that return a reference

```eider
impl Option[T] {
    fn unwrap(self) -> ref T { ... }     // the result is a part of self
}
fn inner(o: Outer) -> ref Rec { o.r }
```

- A function declared `-> ref T` returns a place rooted at one parameter (the body's result
  must be a place expression rooted at it: a field, an element, a payload; E03xx otherwise).
  A call is then a place expression rooted at the argument: `opts[i].unwrap().name` reads the
  name in the List, `let r = inner(outers[i])` is a reference under the protection rule.
- When the argument is a fresh value the result is copied out of it (a reference can't outlive
  the temporary), which is what the function does today.
- Second-class as every reference: not stored in a record, not returned further except by
  another `ref` function, not kept across an invalidating write (E0308).
- Not for `dyn` methods or function values (the caller must know the root), and a trait method
  can be `ref` only if the trait says so.
- `unwrap`, `expect`, `first`, `last` and `Box.get` in std become `ref`; `m.get(k)` cannot (its
  Option is not in the Map), which is why `m[k]` comes first.
- Programs that compile today and would be rejected: `let v = opts[i].unwrap()` followed by a
  write to `opts` while `v` is used. So std's accessors change at a minor release, with the
  fix E0308 already offers (`.copy()`).

### `get` as an argument

`f(m.get(k))` and `f(b.get())` still copy (103 to 107 ns for two in the table). The argument
rule (a later argument that writes the variable makes the earlier one a snapshot, C8.115) is
the right guard, and nothing here changes meaning, so it may come in a patch; it is left out
of 0.10.4 because `call_decl` has more paths (generic, `dyn`, named arguments, defaults,
variadic `print`) than were audited.

## Tests

- tests/safety/fail/s9_*: every write through a lent binding or through a `get` (19 cases,
  E0303 and E0307).
- tests/safety/pass/s9_a_matched_get_survives_a_write.ei, s9_a_loop_variable_survives_a_write.ei:
  writes of the collection while the binding is used compile, as they did.
- tests/safety/run/s9_matched_get_then_write.ei (24 kinds of write in an arm),
  s9_matched_get_then_write_in_an_expression.ei (19 more, inside expressions),
  s9_binding_reads_a_temporary.ei, s9_field_of_a_get.ei, s9_method_on_a_get.ei,
  s9_get_under_ref_and_mutex.ei, s9_value_read_in_place_crosses_to_a_thread.ei,
  s9_defer_writes_after_a_value_read_in_place.ei: outputs recorded with 0.10.3, equal under 0.10.4, no
  allocation left (`-DEI_RT_COUNT_ALLOCS`) and freed memory overwritten (`MALLOC_PERTURB_`).
- tests/safety/run/s9_drop_time_of_a_get.ei, s9_drop_time_of_a_binding.ei,
  s9_drop_closes_a_descriptor.ei: types with a `Drop` that logs (alone, and inside an Option, a
  List, a tuple, an enum, a Box, a generic record), every rule, early exits and a caught trap;
  the log of drops, in order, is the one 0.10.3 prints.
- tests/safety/run/s9_get_in_the_index_of_a_get.ei, s9_names_declared_in_an_arm.ei: a `get`
  nested in the index, the argument or a closure of another; names declared in an arm.
- tests/safety/diff/gen4.ei: generated functions that bind out of a Map, a List and a Box and
  then write them or not, evaluated by the compile-time interpreter (whose values are never
  shared) and by the compiled code; the same programs under 0.10.3 and 0.10.4 give one sum.
  A quarter of the functions use an element type whose `Drop` logs: each value must be dropped
  exactly once, and the order of the drops is part of the sum.
- compiler/tests/ir/lend.ei: the IR of each form, lent and kept.
