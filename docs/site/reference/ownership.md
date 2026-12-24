# Ownership, references, closures and drops: the specification

Status: **specification, checked against eiderc 0.10.5** (#187, part of #246). This page is
the statement that the soundness argument (#188) and the tests are checked against. It is
written as numbered rules. A rule says what every accepted program may rely on, or what the
compiler must reject, and has the error code that enforces it where there is one.

How to read it:

- **Must** and **is** are normative. Where the compiler does something else, one of the two is
  wrong: [Known gaps and open questions](#7-known-gaps-and-open-questions) lists every case
  found so far, and the first of them is a soundness bug in 0.10.5.
- Each rule has an example the compiler accepts and, where the rule rejects something, one it
  rejects. Every example on this page is a doc test (`sh scripts/docs.sh test`): the accepted
  ones are compiled, run and their output compared, the rejected ones must fail with the code
  shown first.
- The rules were derived from `compiler/check.ei`, the tests under `tests/checks` and
  `tests/safety`, and programs written to break each rule. They say what a program means, not
  how the checker is built. The mechanism (which function of the checker does what) is in
  [language-semantics](../../design/language-semantics.md), the reasons for the design in the
  [memory model design note](../../design/memory-model.md), the claim and its trusted base in
  [memory-safety](../../design/memory-safety.md). The [memory model](memory.md) page is the
  same material for someone learning the language.
- A sentence marked **(not re-checked)** was taken from another document and not tried for
  this one.

Rule names: `V` values and places, `R` references, `C` closures, `D` drops, `T` threads, `U`
the trusted surface. The rule IDs `S1` to `S13` of memory-safety are given where a rule here
states one of them more precisely.

## 1. Values and places

### V1. Every value is a value

A value is what it holds. Binding, passing, storing, returning, capturing or sending a value
never lets a change made through one name be seen through another, with these exceptions,
each of which the program writes out:

- a mutable alias (`let mut x = place`, a `mut` pattern binding) and an `inout` argument are
  second names for one place, for as long as they live (R2, R6);
- a handle (`Ref[T]`, `Mutex[T]`, `Chan[T]`, `Task[T]`) names a shared object; copies of the
  handle share it (R14, T1).

There is no null and no uninitialised binding: a declaration has a value (`let x: i32` without
`=` is a syntax error, E0001; S4).

```eider
type Order = { qty: i32, tags: List[i32] }

fn main() uses io {
    let mut a = Order(1, List[1, 2])
    let mut kept: List[Order] = List.new()
    kept.push(a)               // stored: kept[0] is a value of its own
    a.tags.push(3)
    a.qty = 9
    print(kept[0].tags)
    print(kept[0].qty)
}
```

```output
[1, 2]
1
```

### V2. Places and fresh values

A **place** is a variable in scope (a `let`, a parameter, `self`, a pattern or loop binding),
or a chain of fields (`p.name`, `pair.0`), List or array elements (`xs[i]`) and pattern
bindings rooted at one. Every other expression is a **fresh value**: a literal, a call, a
method call, an operator, a constructor, a closure, an `if`, `match` or block, and a field or
element of any of those (`make().x`).

What is *not* a place:

- the value in a `Map` and the contents of a `Box`, a `Ref` or a `Mutex`. `m.get(k)`,
  `b.get()`, `r.get()` and `mx.get()` return values; the contents of a `Ref` or `Mutex` are
  reached as a place only inside the closure given to `read`, `update` or `modify`, where
  they are that closure's parameter (R14);
- the inside of a `dyn` value, a fn value and a generator: they are changed only through
  their own methods.

The index expressions of a place are evaluated once, where the place is bound or used, and
checked there (S1). A failed check traps.

```eider
type P = { name: String, at: (i32, i32) }

fn main() uses io {
    let mut ps = List[P(String.from("a"), (1, 2))]
    ps[0].at.1 = 7             // a place: variable, element, field, tuple field
    print(ps[0].at.1)
    let n = P(String.from("b"), (3, 4)).name   // a field of a fresh value: fresh
    print(n)
}
```

```output
7
b
```

### V3. What a binding is

| Form | Initialiser | The binding is |
|---|---|---|
| `let x = e` | a fresh value | the **owner** of the value |
| `let x = e` | a place of a scalar type | the owner of a **copy** |
| `let x = e` | any other place | a **read-only reference** to the place (R1) |
| `let mut x = e` | a fresh value | a mutable variable that owns the value |
| `let mut x = e` | a place of a scalar type | a mutable variable that owns a copy |
| `let mut x = e` | any other place | a **mutable alias** of the place (R2) |

A **scalar** type is an integer, a float, `bool`, `str`, `()` or an enum none of whose
variants has fields. Pattern bindings follow the same table for each name (R3). A name is
declared once in a scope ([E0305](errors.md#e0305)); an inner scope may shadow it.

```eider
fn main() uses io {
    let mut xs = List[List[1], List[2]]
    let n = xs.len()           // fresh: n owns it
    let first = xs[0][0]       // a scalar place: a copy
    xs[0][0] = 50
    print(first)
    print(n)
}
```

```output
1
2
```

```eider,compile_fail=E0305
fn main() uses io {
    let a = 1
    let a = 2
    print(a)
}
```

### V4. Writing needs write access

A place may be written (assigned, changed by a method, passed `inout`, the receiver of
`take` or `replace`) only if its root variable is writable: a `let mut` variable, an `inout`
parameter (or `inout self`), or a mutable alias. Everything else is read-only: a `let`
binding, a parameter, `self`, a `for` variable, a pattern binding without `mut`, a variable
captured by a closure, a constant. Writing a read-only place, or a fresh value, is
[E0303](errors.md#e0303) (S8).

```eider
fn total(xs: List[i32]) -> i32 {
    let mut t = 0
    for x in xs { t += x }
    t
}

fn main() uses io {
    print(total(List[1, 2, 3]))
}
```

```output
6
```

```eider,compile_fail=E0303
fn grow(xs: List[i32]) {
    xs.push(1)                 // a parameter is read-only
}

fn main() {}
```

### V5. Copies

A value is copied **implicitly** where it leaves a place for a new owner: stored in a field,
an element or a collection, passed to a constructor, returned, captured by a closure (C1),
sent to a thread (T2), or bound by a `for` loop. An implicit copy never runs user code.

`x.copy()` is the **explicit** copy (the `Copy` trait). It is what a scope uses to get a
value of its own from a place. It runs a type's own `Copy` impl where there is one, makes a
new `Ref` or `Mutex` holding a copy of the contents, and gives a record with its own `Drop`
a second value (D6). `Task` and `Chan` have no `Copy`, nor has anything that holds one
([E0601](errors.md#e0601)); a `dyn` value has no `copy` method (E0115).

After either kind of copy the two values are independent (V1).

```eider
fn main() uses io {
    let mut xs = List[1, 2]
    let mut ys = xs.copy()     // let mut ys = xs would be an alias of xs
    ys.push(3)
    print(xs)
    print(ys)
}
```

```output
[1, 2]
[1, 2, 3]
```

```eider,compile_fail=E0601
fn main() {
    let c: Chan[i32] = Chan.new()
    let d = c.copy()
}
```

### V6. Moves

A fresh value moves into its owner: nothing is copied when it is bound, passed, stored or
returned. A value leaves a place without a copy only through `x.replace(v)` (the old value
is the result, `v` moves in) and `x.take()` (`replace` with the type's `Default`). Both need
a writable place (V4) and count as writes of it (R9). There is no other move: using a
variable never makes it unusable.

```eider
fn main() uses io {
    let mut names = List[String.from("a"), String.from("b")]
    let all = names.take()     // names is empty now; nothing was copied
    let old = names.replace(List[String.from("c")])
    print(all)
    print(old.len())
    print(names)
}
```

```output
["a", "b"]
0
["c"]
```

### V7. What the compiler may do without the program noticing

The following are implementations of V1 to V6, not part of the language. A program must not
be able to tell whether they happened, except by its speed and memory use.

1. **Copy-on-write.** `String`, `List`, `Map`, `Box`, closures and `dyn` values keep their
   heap data in buffers with a reference count. A copy is a count; the first write to a
   buffer with more than one holder copies the buffer first.
2. **Reads in place (0.10.4).** A value read out of a collection (`match m.get(k)`,
   `b.get().name`, the variable of a `for`, the bindings of a pattern over a fresh value) is
   read where it is, with no copy and no count, when nothing can write the collection while
   the value is used. Where a write is possible the copy is made.
3. **Constant tables (0.10.5).** A `comptime` constant that is a List of plain data is laid
   out in the program's read-only data and read there. It is an ordinary `List[T]`: a copy
   that is written is copied first.
4. **By-reference capture.** A closure that runs before the call it is an argument of
   returns uses the variables themselves instead of copies (C2).
5. **Snapshots of operands** (R11) are counted copies the compiler takes and drops itself.

The one place where sharing *is* visible is a record with its own `Drop`: how many times
`drop` runs depends on which copies were ever written (D6). That is a rule of the language,
stated there, not an optimisation.

`eiderc lint` reports two costs these mechanisms hide: `escape_copy` (a write that copies a
whole buffer because an earlier implicit copy still shares it) and `needless_copy` (a
`.copy()` of a value that is already fresh). `ref_cycle` reports a type whose values can form
a cycle of `Ref`s, which is never freed (D8).

```eider
fn primes() -> List[u32] { List[2, 3, 5, 7] }
const P: List[u32] = comptime primes()

fn main() uses io {
    let mut mine = P           // a constant is a fresh value at each use
    mine[0] = 99               // the table itself is never written
    let mut m: Map[i32, List[i32]] = Map.new()
    m.insert(1, List[1, 2])
    match m.get(1) {
        Some(v) => {
            m.remove(1)        // the arm writes the Map: v is a copy, and still [1, 2]
            print(v)
        },
        None => {}
    }
    print(P[0])
    print(mine[0])
}
```

```output
[1, 2]
2
99
```

## 2. References

Every way a second name for a value arises, and how long it lives:

| Construct | What it is | Lives |
|---|---|---|
| `let x = place` (non-scalar) | read-only reference (R1) | to the end of its block |
| `let mut x = place` (non-scalar) | mutable alias (R2) | to the end of its block |
| a pattern binding over a place (`match`, `if let`, `while let`, `let (a, b) =`) | read-only reference, or with `mut` a mutable alias (R3) | to the end of the arm or block |
| a pattern binding over a fresh value | owns its part | to the end of the arm or block |
| a `for` variable | owns a copy of its element; read-only (R4) | one iteration |
| a parameter, `self` | read-only reference to the caller's argument (R5) | the call |
| an `inout` parameter, `inout self` | mutable reference to the caller's place (R6) | the call |
| a closure's capture | a copy, or the variable itself for the call it is an argument of (C1, C2) | the closure, or the call |
| a closure's parameter | as a function's (R5, R6) | one call of the closure |
| the parameter of the closure given to `Ref.read`, `Ref.update`, `Mutex.update`, `Mutex.modify` | the contents of the cell (R14) | that call |
| a `Ref`, `Mutex`, `Chan` or `Task` handle | a counted handle to a shared object (R14, T1) | while any holder has it |
| an element or value read from a collection, a `Box` or a `dyn` | a value (V5, V7) | as any value |

No other construct makes a reference. In particular a field, an element, a function result
and a type argument cannot be one (R7).

### R1. `let x = place` is a read-only reference

`x` has no storage. Each use of `x` reads the place as it is at that use. `x` cannot be
written or written through (E0303, V4). The reference is **live** from its binding to its
last use on any path through the function (R8).

```eider
type Order = { qty: i32, name: String }

fn main() uses io {
    let mut orders = List[Order(1, String.from("a")), Order(2, String.from("b"))]
    let mut i: usize = 1
    let o = orders[i]          // the index is evaluated and checked here, once
    i = 0
    print(o.name)
}
```

```output
b
```

```eider,compile_fail=E0303
type Order = { qty: i32 }

fn main() {
    let mut orders = List[Order(1)]
    let o = orders[0]
    o.qty = 5
}
```

### R2. `let mut x = place` is a mutable alias, and cannot add write access

A write through `x` is a write of the place, and a write of the place is seen through `x`.
The place's root must itself be writable (V4); otherwise the binding is
[E0307](errors.md#e0307). So write access is never gained by renaming.

```eider
type Order = { qty: i32 }

fn main() uses io {
    let mut orders = List[Order(1)]
    let mut m = orders[0]
    m.qty += 1
    orders[0].qty += 10
    print(m.qty)
}
```

```output
12
```

```eider,compile_fail=E0307
fn grow(xs: List[i32]) -> List[i32] {
    let mut ys = xs            // xs is read-only: write xs.copy()
    ys.push(1)
    ys
}

fn main() {}
```

### R3. Pattern bindings

When the scrutinee is a place, each binding is a read-only reference into it (into the
payload of the variant, the tuple element, the field), a copy when its type is scalar, and a
mutable alias when written `mut x` (E0307 as in R2). When the scrutinee is fresh, each
binding owns its part. A `match` guard is inside the life of its arm's bindings.

```eider
type Job = | Pending(List[i32]) | Done

fn main() uses io {
    let mut j = Pending(List[1])
    match j {
        Pending(mut ids) => { ids.push(2) },   // an alias into the payload
        Done => {}
    }
    if let Pending(ids) = j { print(ids) }
}
```

```output
[1, 2]
```

```eider,compile_fail=E0308
type Job = | Pending(String) | Done

fn main() uses io {
    let mut j = Pending(String.from("a"))
    match j {
        Pending(name) => {
            j = Done           // frees the payload `name` refers into
            print(name)
        },
        Done => {}
    }
}
```

### R4. `for` iterates a snapshot, and its variable is a copy

`for x in e` walks the sequence as it was when the loop started, each element once, whatever
the body does to `e`. `x` is a read-only copy of the element (a `let mut` of it is E0307).

```eider
fn main() uses io {
    let mut xs = List[1, 2]
    for x in xs {
        xs.push(x + 10)        // not visited
        xs[0] = 0              // not seen by the loop
        print(x)
    }
    print(xs)
}
```

```output
1
2
[0, 2, 11, 12]
```

```eider,compile_fail=E0307
fn main() {
    let xs = List[List[1]]
    for x in xs {
        let mut a = x
        a.push(2)
    }
}
```

### R5. Parameters are read-only references

A parameter (and `self`) is a read-only reference to the caller's argument for the length of
the call. Passing a place copies nothing. The callee cannot change it (E0303, V4), and
nothing else can change it during the call (R10, R11).

```eider
fn longest(xs: List[String]) -> String {
    let mut best = xs[0].copy()    // a copy: `let mut best = xs[0]` would be E0307 (R2)
    for x in xs { if x.len() > best.len() { best = x } }
    best                           // returned: the caller owns it (R7)
}

fn main() uses io {
    let names = List[String.from("a"), String.from("abc")]
    print(longest(names))
    print(names.len())
}
```

```output
abc
2
```

```eider,compile_fail=E0303
type Order = { qty: i32, name: String }

fn rename(o: Order) {
    o.name = String.from("x")      // a parameter is read-only
}

fn main() {}
```

### R6. `inout` is a mutable reference for one call

An `inout` parameter is a second name for the caller's place while the call runs. The
argument must be written `inout place` and an ordinary argument must not be
([E0304](errors.md#e0304)); the place must be writable (E0303, V4). The same holds for
`inout self`, for the `inout` parameters of a closure and for a call through a fn value.

```eider
fn bump(inout n: i32, by: i32) { n += by }

fn main() uses io {
    let mut k = 1
    bump(inout k, 2)
    let g: fn(inout i32, i32) = bump
    g(inout k, 10)
    print(k)
}
```

```output
13
```

```eider,compile_fail=E0304
fn bump(inout n: i32) { n += 1 }

fn main() {
    let mut x = 1
    bump(x)
}
```

### R7. No reference outlives its scope

`inout` is a way of passing an argument, not a type: it cannot be a field, a result or a type
argument ([E0302](errors.md#e0302); S6). A reference that is returned, stored, captured or
sent is copied at that point (V5), so what leaves the scope is a value. There are therefore
no lifetimes to declare.

```eider
fn first(xs: List[String]) -> String {
    let o = xs[0]
    o                          // the caller gets a value
}

fn main() uses io {
    let mut xs = List[String.from("a")]
    let f = first(xs)
    xs[0].push_str("!")
    print(f)
}
```

```output
a
```

```eider,compile_fail=E0302
type Cache = { slot: inout i32 }

fn main() {}
```

### R8. Liveness

A reference or alias is live at a point if some path from that point reaches a use of it.
Uses are: reading or writing through it, passing it, capturing it in a closure (where the
closure is made), iterating it, and the body of a `defer` on each exit the `defer` runs on.
Both branches of an `if` and every arm of a `match` count; a loop counts as often as it may
run; `return`, `break`, `continue`, `?` and a trap end a path.

R9 and R10 forbid writes only while a reference is live, so the same write is accepted after
the last use and rejected before it.

```eider
fn main() uses io {
    let mut xs = List[String.from("a")]
    let o = xs[0]
    print(o)                   // the last use of o
    xs.clear()                 // accepted
    print(xs.len())
}
```

```output
a
0
```

```eider,compile_fail=E0308
fn main() uses io {
    let mut xs = List[String.from("a")]
    let o = xs[0]
    let mut i = 0
    while i < 2 {
        if i == 1 { print(o) } // reached after the clear of the first round
        xs.clear()
        i += 1
    }
}
```

### R9. The protection rule

While a reference `r` to place `R` is live, a write of place `W` is rejected with
[E0308](errors.md#e0308), at the write, in two cases (S9). Paths are compared step by step;
two index steps always compare equal (`xs[i]` and `xs[j]` are the same place for this rule),
field steps by field, payload steps by variant and field.

1. **The write invalidates the reference**: `W` is `R` or a place `R` is inside of, and the
   part of `R` below `W` goes through a List element, a field of a record with its own
   `Drop`, or an enum payload. This applies to read-only references and to mutable aliases.
   The memory `r` points into may be freed, moved or belong to another variant afterwards.
2. **The write changes what a read-only reference names**: `W` and `R` overlap (one is the
   other or inside the other). This applies to read-only references only: an alias is meant
   to see writes of its place.

A **write** is: an assignment or compound assignment; `take` and `replace`; a method that
changes its receiver (`push`, `pop`, `insert`, `remove`, `clear`, `truncate`, `extend`,
`push_str`, `append`, `push_byte`, `Map.insert`, `Map.remove`, `Box.set`, and the others
that need a writable receiver); passing the place `inout`, as an argument, as `inout self`
(a `dyn` method included) or to a fn value; and a write through a mutable alias, which is a
write of the place the alias names. Binding a mutable alias is not a write.

Not rejected: a write of a place that does not overlap the reference (another variable,
another field of the same record), any write after the last use (R8), and the write of a
place of scalar type that a `let` copied (V3).

Why: case 1 is a use after free, or a read of one variant's payload as another's. Case 2
keeps V1 for references: a name the program bound with `let` does not change value.

```eider
type Order = { qty: i32, name: String }

fn main() uses io {
    let mut o = Order(1, String.from("a"))
    let n = o.name
    o.qty = 5                  // another field: accepted
    print(n)
    let mut orders = List[o.copy()]
    let mut m = orders[0]      // an alias
    orders[0].qty = 7          // overlaps an alias: accepted, and seen through it
    print(m.qty)
}
```

```output
a
7
```

```eider,compile_fail=E0308
fn main() uses io {
    let mut xs = List[String.from("a")]
    let o = xs[0]
    xs.push(String.from("b"))  // may move the buffer o points into
    print(o)
}
```

```eider,compile_fail=E0308
type Order = { qty: i32, name: String }

fn main() uses io {
    let mut o = Order(1, String.from("a"))
    let n = o.name
    o.name = String.from("b")  // changes what n names
    print(n)
}
```

**The exception: `swap`.** `xs.swap(i, j)` is not rejected while a reference into `xs` is
live. It frees nothing, and the reference then reads the element that is in its place after
the swap. This is the one write that changes what a live read-only reference reads; see
[gap 4](#7-known-gaps-and-open-questions).

```eider
fn main() uses io {
    let mut xs = List[String.from("a"), String.from("b")]
    let o = xs[0]
    xs.swap(0, 1)
    print(o)
}
```

```output
b
```

### R10. Exclusivity of `inout` in one call

In one call, a place passed `inout` (or as `inout self`) must not overlap any other place the
call borrows: another `inout` argument, an argument that is a place of a non-scalar type, or
a read-only receiver ([E0301](errors.md#e0301); S7). For this rule a borrow is the root
variable and the fields below it up to the first element: `s.a` and `s.b` are disjoint,
`xs[0]` and `xs[1]` overlap, a reference or alias counts as the whole variable it refers
into.

Exempt, because the argument is a value of its own before the `inout` access begins:

- an argument that is a call, a method call, an operator, a cast, a `?`, or an `if`, `match`
  or block: `xs.push(xs.len())`, `reg.add(reg.count())`;
- an argument that is a place of scalar type: `bump(inout s, s.k)`, `p.add(p.x)`.

Why: inside the callee an `inout` parameter and every other parameter are assumed to be
different memory (R5). With an overlap the callee could free or change what another
parameter names.

```eider
type S = { a: List[i32], b: List[i32], k: i32 }

fn move_all(inout from: List[i32], inout to: List[i32]) {
    for x in from { to.push(x) }
    from.clear()
}

fn add(inout xs: List[i32], n: i32) { xs.push(n) }

fn main() uses io {
    let mut s = S(List[1, 2], List.new(), 7)
    move_all(inout s.a, inout s.b)     // disjoint fields
    add(inout s.b, s.k)                // a scalar place: a copy
    add(inout s.b, s.b.len() as i32)   // a call: evaluated first
    print(s.b)
}
```

```output
[1, 2, 7, 3]
```

```eider,compile_fail=E0301
fn move_all(inout from: List[i32], inout to: List[i32]) {
    for x in from { to.push(x) }
    from.clear()
}

fn main() {
    let mut xs = List[List[1], List[2]]
    move_all(inout xs[0], inout xs[1]) // two elements of one List
}
```

```eider,compile_fail=E0301
fn keep(inout xs: List[String], first: String) {
    xs.clear()
    xs.push(first)
}

fn main() {
    let mut xs = List[String.from("a")]
    keep(inout xs, xs[0])              // read while borrowed inout
}
```

### R11. Operands are evaluated left to right, and an earlier operand is not changed by a later one

The operands of an expression (the receiver, then the arguments; the elements of a literal;
the two sides of an operator) are evaluated left to right. An operand's value is the value
its place had when the operand was evaluated: if a later operand of the same expression
writes that place, the earlier operand is unaffected (the compiler reads it as a counted
copy, a *snapshot*, where a later operand can write its variable).

Three orders differ from left to right, each so that the access happens after everything
that could invalidate it:

- the place of an `inout` argument, of an `inout self` receiver and of an assignment's left
  side is located (and its indices checked) after the other operands are evaluated;
- the index of `xs[i]` is evaluated before the element is read;
- a `Ref`, `Mutex`, `Chan` or `Task` receiver is read after the arguments when an argument
  can write the variable that holds the handle.

So a later operand that shrinks a List makes an earlier index of the same expression trap
(S1) instead of reading freed memory.

```eider
fn wreck(inout xs: List[String]) -> usize {
    xs.clear()
    0
}

fn both(a: String, n: usize) -> String { a }

fn main() uses io {
    let mut xs = List[String.from("kept")]
    print(both(xs[0], wreck(inout xs)))    // xs[0] was read first: its value is kept
    print(xs.len())
}
```

```output
kept
0
```

```eider,trap
fn wreck(inout xs: List[String]) -> String {
    xs.clear()
    String.from("b")
}

fn main() {
    let mut xs = List[String.from("a")]
    xs[0] = wreck(inout xs)                // the element is located after the right side
}
```

This rule did not hold in 0.10.5 when the earlier operand was reached through a reference or
a mutable alias; 0.10.6 fixed it: see [gap 1](#7-known-gaps-and-open-questions).

### R12. Map values, Box contents and `dyn` values are reached by value

`m.get(k)`, `xs.get(i)` and `b.get()` give a value (V5), which the compiler may read in
place (V7). Nothing refers into a Map or a Box, so the protection rule has no case for them:
changing the collection while such a value is in use is accepted and does not change the
value. A `Box` or `dyn` variable is itself a place (a `let` of it is a reference to the
variable, and `b.set(v)` or an `inout self` method of a `dyn` is a write of it for R9).

```eider
fn main() uses io {
    let mut m: Map[i32, String] = Map.new()
    m.insert(1, String.from("a"))
    let v = m.get(1)
    m.remove(1)
    print(v)
    let mut b = Box.new(List[1])
    let was = b.get()
    b.set(List[2])
    print(was)
}
```

```output
Some("a")
[1]
```

```eider,compile_fail=E0308
fn main() uses io {
    let mut b = Box.new(List[1])
    let o = b                  // a reference to the variable b
    b.set(List[2])
    print(o.get())
}
```

### R13. Generators hold values

A `gen fn` cannot take an `inout` parameter (E0001: it runs after the call has returned). The
generator holds copies of its arguments. References and aliases inside its body follow the
rules above within one resumption and across `yield`, and nothing outside the generator can
reach what they refer to.

```eider
gen fn names(xs: List[String]) -> String {
    let first = xs[0]
    yield first
    yield first
}

fn main() uses io {
    let mut xs = List[String.from("a")]
    let mut g = names(xs)
    print(g.next())
    xs.clear()                 // the generator has its own xs
    print(g.next())
}
```

```output
Some("a")
Some("a")
```

### R14. `Ref[T]` and `Mutex[T]`: exclusivity checked when the program runs

A `Ref[T]` is a shared mutable cell for one thread; binding, passing, storing and capturing
it share the cell. Its contents are a place only as the parameter of the closure given to
`read` (read-only) or `update` (`inout`). The cell records the accesses in progress, and an
access that would break exclusivity **traps**:

| In progress | `read`, `get`, `.copy()` | `update`, `set` |
|---|---|---|
| nothing | allowed | allowed |
| reads | allowed | trap `Ref updated while it is being read` |
| an update | trap `Ref read while it is being updated` | trap `Ref updated while it is already being updated` |

`Mutex[T]` is the same for threads: `update` and `modify` run their closure under the lock,
`get` and `set` copy in and out, and locking a Mutex the task already holds traps (`cannot
lock a mutex`).

This is the only exclusivity rule that is checked at run time. A trap is defined behaviour
(S13).

```eider
fn main() uses io {
    let r = Ref.new(List[1])
    let other = r              // the same cell
    other.update(|inout xs| xs.push(2))
    print(r.read(|xs| xs.len()))
}
```

```output
2
```

```eider,trap
fn main() {
    let r = Ref.new(List[1])
    let other = r
    r.read(|xs| {
        other.set(List.new())  // a write while the contents are being read
    })
}
```

### The error codes of this family

| Code | Rule it enforces | Here |
|---|---|---|
| [E0301](errors.md#e0301) | a place passed `inout` is not borrowed again by the same call | R10 |
| [E0302](errors.md#e0302) | `inout` is not a type: no reference in a field, a result or a type argument | R7 |
| [E0303](errors.md#e0303) | a write needs a writable place; a closure cannot write what it captures | V4, C3 |
| [E0304](errors.md#e0304) | `inout` is written at the argument exactly where the parameter has it | R6, C4 |
| [E0305](errors.md#e0305) | a name is declared once in a scope | V3 |
| [E0306](errors.md#e0306) | `break` and `continue` leave a loop of the same function (not an ownership rule; it keeps the exit paths of D3 well defined) | D3 |
| [E0307](errors.md#e0307) | a mutable alias cannot be made of a read-only place | R2, R3, R4 |
| [E0308](errors.md#e0308) | the protection rule: no write that invalidates a live reference or changes a live read-only one | R9 |
| [E0309](errors.md#e0309) | a `defer` body cannot leave the block it runs for | D3 |
| [E0310](errors.md#e0310) | `errdefer` only in a function that can fail | D3 |
| [E0411](errors.md#e0411) | a `Ref` cannot cross to another thread | T3 |
| [E0601](errors.md#e0601) | `.copy()` needs `Copy` (`Task` and `Chan` have none), `take` needs `Default` | V5, V6 |
| [E0606](errors.md#e0606) | `Drop` is for records, for all instances, and `drop` declares no capability but `ffi` | D6 |
| E0115 | `drop` cannot be called | D6 |
| E0001 | a binding has a value; a generator has no `inout` parameter | V1, R13 |
| a trap | `Ref` and `Mutex` exclusivity; an index out of bounds; a `Ref` hidden in a fn value, `dyn` or generator that crosses a thread | R14, R11, T3 |

## 3. Closures

### C1. A closure captures values

A closure captures each variable it uses by copying its value when the closure is made (V5).
Later writes to the variable are not seen by the closure, and the closure's value does not
depend on the variable's scope: it may be stored, returned and called later. Capturing a
reference captures a copy of what it names, and is a use of the reference at the point where
the closure is made (R8).

```eider
fn counter_from(start: i32) -> fn() -> i32 {
    || start + 1               // escapes: it holds its own copy of start
}

fn main() uses io {
    let mut xs = List[1, 2]
    let o = xs
    let f = || o.len()
    xs.push(3)                 // accepted: f holds a copy, and o is not used later
    print(f())
    let g = counter_from(41)
    print(g())
}
```

```output
2
42
```

```eider,compile_fail=E0308
fn main() uses io {
    let mut xs = List[String.from("a")]
    let o = xs[0]
    xs.clear()
    let f = || o.len()         // a use of o after the write
    print(f())
}
```

### C2. A closure that cannot outlive its call may use the variables themselves

A closure literal written directly as the argument of `map`, `filter`, `fold`, `for_each`,
`any` or `all` on a List, of `Ref.read` or `Ref.update`, of `Mutex.update` or `Mutex.modify`,
or of `Task.catch` runs before that call returns and is not kept. It captures **by
reference**: it reads the variables where they are and nothing is copied. The program cannot
observe the difference from C1 (V7), because by C3 the closure cannot write them and nothing
else runs during the call. In the body of a generator every capture is a copy.

```eider
fn main() uses io {
    let big = List[1, 2, 3]
    let total = Ref.new(0)
    big.for_each(|x| { total.update(|inout t| { t += x * (big.len() as i32) }) })
    print(total.get())
}
```

```output
18
```

### C3. What a closure may write

A closure may write its own locals, its own `inout` parameters, and shared state through a
handle it captured (`Ref`, `Mutex`, `Chan`). It cannot assign to, change or pass `inout` a
variable it captures, in either capture mode ([E0303](errors.md#e0303)).

```eider
fn main() uses io {
    let hits = Ref.new(0)
    let hit = || -> () { hits.update(|inout n| { n += 1 }) }
    hit()
    hit()
    print(hits.get())
}
```

```output
2
```

```eider,compile_fail=E0303
fn main() uses io {
    let mut n = 0
    let xs = List[1, 2]
    xs.for_each(|x| { n += x })
    print(n)
}
```

### C4. `inout` parameters of closures

A fn type may have `inout` parameters (`fn(inout T, U) -> R`). A closure declares one as
`|inout x|` and must do so exactly where the expected type has it (E0304). A call through
the fn value follows R6, R9 and R10 like a call of a named function. A closure called with
an `inout` place that it also captured sees its captured copy, not the place.

```eider
fn main() uses io {
    let mut xs = List[1]
    let f = |inout l: List[i32]| -> usize {
        l.push(2)
        xs.len()               // the captured copy: still [1]
    }
    print(f(inout xs))
    print(xs)
}
```

```output
1
[1, 2]
```

```eider,compile_fail=E0304
fn apply(f: fn(inout i32), inout v: i32) { f(inout v) }

fn main() {
    let mut k = 1
    apply(|x| {}, inout k)     // the type says inout
}
```

### C5. Closures that cross to another thread

`spawn` takes its closure by value. What the closure captured crosses with it and is made
the new thread's own (T2). A closure written at `spawn(...)` that captures a `Ref` is
[E0411](errors.md#e0411). A fn value's type does not show its captures, so a closure made
first and spawned later is checked when it crosses, and traps (`a Ref can't be sent to
another thread`); the same holds for a `Ref` inside a `dyn` value or a generator (T3).

```eider
fn main() uses io, threads {
    let mut xs = List[1, 2, 3]
    let t = spawn(|| -> usize { xs.len() })
    xs.push(4)                 // the task has its own xs
    print(t.join())
    print(xs.len())
}
```

```output
3
4
```

```eider,compile_fail=E0411
fn main() uses threads {
    let r = Ref.new(1)
    let t = spawn(|| r.get())
}
```

```eider,trap
fn main() uses threads {
    let r = Ref.new(1)
    let f = || r.get()         // the capture is not visible in fn() -> i32
    let t = spawn(f)
}
```

## 4. Drops

### D1. A value is dropped once, when its last holder goes

Every value is dropped exactly once (S5; the exceptions are D4, D6 and D8), when the last
holder of it goes: the variable that owns it reaches the end of its scope, the value is
overwritten, the collection or record that holds it is dropped, or the closure that captured
it is. Dropping releases its memory and drops its parts. A reference, an alias and an `inout`
parameter own nothing and drop nothing.

A value that was moved (V6) is dropped by its new owner. A value returned from a function is
the caller's.

### D2. Order

- Within a block, values are dropped in reverse order of creation.
- A record or tuple drops its fields in declaration order, a List its elements from the
  first to the last.
- A **temporary** (a fresh value that is not bound, stored or returned, such as an argument
  built in place or the result of a call that is only read) lives to the end of the block
  whose statement made it, and is dropped there in the same reverse order.
- An assignment `p = v` evaluates `v`, then drops the old value of `p`, then stores. A value
  removed by a method (`pop`, `remove`, `replace`, `take`) is the method's result and is
  dropped as that.

### D3. Every exit path

The values a block owns are dropped when control leaves it by any path: its end, `return`,
`break` and `continue` (labeled ones too, for every block they leave, innermost first), `?`
on the failing branch, a `match` arm. A `defer` statement runs when its block is left, before
the values declared ahead of it in that block are dropped, and after those declared later;
`errdefer` runs only when the function returns an `Err` or a `None`. A deferred statement
cannot itself leave the block ([E0309](errors.md#e0309)), and `errdefer` needs a function
that can fail ([E0310](errors.md#e0310)).

The examples of this section log from `drop` through a `Ref`, because `drop` cannot print
(D6). `Log` has its own `Copy` that shares the cell, so every copy of a `Res` logs to the
same list.

```eider
type Log = { l: Ref[List[String]] }
impl Copy for Log { fn copy(self) -> Log { Log(self.l) } }
type Res = { name: String, log: Log }

impl Drop for Res {
    fn drop(inout self) {
        let n = self.name.copy()
        self.log.l.update(|inout xs| xs.push(n))
    }
}

fn res(s: str, log: Log) -> Res { Res(String.from(s), log) }
fn size(r: Res) -> usize { r.name.len() }

fn show(log: Log, what: str) uses io {
    print("{what}: {log.l.get()}")
    log.l.set(List.new())
}

type Pair = { first: Res, second: Res }

fn early(log: Log, k: i32) -> Option[i32] {
    let a = res("a", log)
    defer log.l.update(|inout xs| xs.push(String.from("defer 1")))
    if k == 1 { return Some(1) }
    let b = res("b", log)
    defer log.l.update(|inout xs| xs.push(String.from("defer 2")))
    let o: Option[i32] = if k == 2 { None } else { Some(5) }
    let v = o?
    let c = res("c", log)
    Some(v)
}

fn main() uses io {
    let log = Log(Ref.new(List.new()))
    early(log, 1)
    show(log, "return")
    early(log, 2)
    show(log, "?")
    early(log, 3)
    show(log, "end")
    {
        let p = Pair(res("p.first", log), res("p.second", log))
        let l = List[res("l.0", log), res("l.1", log)]
    }
    show(log, "parts")
    {
        let n = size(res("temporary", log))
        show(log, "after the statement")
        let x = res("x", log)
    }
    show(log, "end of the block")
    let mut y = res("y1", log)
    y = res("y2", log)
    show(log, "assignment")
    for i in 0..2 {
        let z = res("z", log)
        if i == 0 { continue }
        break
    }
    show(log, "loop")
}
```

```output
return: ["defer 1", "a"]
?: ["defer 2", "b", "defer 1", "a"]
end: ["c", "defer 2", "b", "defer 1", "a"]
parts: ["l.0", "l.1", "p.first", "p.second"]
after the statement: []
end of the block: ["x", "temporary"]
assignment: ["y1"]
loop: ["z", "z"]
```

```eider,compile_fail=E0309
fn first(xs: List[i32]) -> i32 {
    defer { return 0 }
    xs[0]
}

fn main() {}
```

```eider,compile_fail=E0310
fn close() uses io {
    errdefer print("undo")
    print("work")
}

fn main() uses io { close() }
```

### D4. A trap drops nothing

A trap does not unwind. With no `Task.catch` around it the process ends (exit 101) and
nothing is dropped. Inside `Task.catch(f)` the call that trapped is abandoned: what its
frames owned is **not** dropped, their `defer`s do not run, and `Task.catch` returns `Err`
with the trap's text. That is a leak, not a memory error: nothing the abandoned frames owned
is reachable afterwards, and what was shared with them stays counted. State they changed
stays changed:

- a variable captured by `f` cannot have been written (C3);
- a `Mutex` whose `modify` closure trapped is unlocked, with the value as the closure left
  it, possibly half changed; one whose `update` closure trapped is unlocked with the value it
  had;
- a `Ref` whose `read` or `update` closure trapped keeps that access recorded: every later
  access that conflicts with it (R14) traps;
- a `Chan` keeps what was sent.

```eider
type Log = { l: Ref[List[String]] }
impl Copy for Log { fn copy(self) -> Log { Log(self.l) } }
type Res = { name: String, log: Log }

impl Drop for Res {
    fn drop(inout self) {
        let n = self.name.copy()
        self.log.l.update(|inout xs| xs.push(n))
    }
}

fn at(xs: List[i32], i: usize) -> i32 { xs[i] }

fn main() uses io {
    let log = Log(Ref.new(List.new()))
    let got = Task.catch(|| -> i32 {
        let inside = Res(String.from("inside"), log)
        defer log.l.update(|inout xs| xs.push(String.from("defer")))
        at(List[1], 9)
    })
    print(got.is_ok())
    print(log.l.get())         // neither the drop nor the defer ran
    let r = Ref.new(List[1])
    let again = Task.catch(|| -> i32 { r.read(|xs| at(xs, 9)) })
    print(r.get())             // a read is still allowed
    let third = Task.catch(|| -> i32 {
        r.set(List[2])         // an update is not: the read is still recorded
        1
    })
    print(third.is_ok())
}
```

```output
false
[]
[1]
false
```

### D5. Reassignment and temporaries

Covered by D2; stated separately because programs depend on it: the old value of an assigned
place is dropped after the new value has been computed (so the right side may read the
place), and a temporary's `drop` runs at the end of the block, not at the end of the
statement. The example under D3 shows both.

### D6. A type's own `Drop`

`Drop` can be implemented for a record (not an enum, a tuple or another type), for all its
instances; `drop` takes `inout self` and declares no capability except `ffi`
([E0606](errors.md#e0606)). `drop` cannot be called (E0115): it runs by D1.

A record with its own `Drop` is **one value while it is only copied implicitly**: binding,
storing, passing, returning and capturing it share it, and so does sending it to another thread
(T2); `drop` runs once, when the last of those holders goes, on whichever thread that is,
before the fields are dropped. It becomes **two values**, each dropped
once, when:

- it is copied with `.copy()`; or
- one of the holders is written (the writer gets a copy of its own first, through the type's
  own `Copy` if it has one).

(To 0.10.6 it also became two values when it crossed to another thread while another holder kept
it, so a descriptor sent through a channel was closed under its receiver: #296.)

What `drop` may do: read and write `self`, call any function that needs no capability, use
handles the value holds. It may hand `self` to another holder (store it through a `Ref`);
the value then stays alive with that holder, and `drop` runs **again** when that holder goes.
This is the one case where a value's `drop` runs more than once (D1). `drop` runs wherever
the last holder goes: at the end of a scope, inside an assignment, inside `clear` or `set`,
in a container's cleanup, on another thread. If it traps, D4 applies. A `drop` that accesses
a `Ref` whose `update` is in progress traps by R14: this happens when the dropped value is
removed by that update's closure.

```eider
type Log = { l: Ref[List[String]] }
impl Copy for Log { fn copy(self) -> Log { Log(self.l) } }
type Res = { name: String, log: Log }

impl Drop for Res {
    fn drop(inout self) {
        let n = self.name.copy()
        self.log.l.update(|inout xs| xs.push(n))
    }
}

fn show(log: Log, what: str) uses io {
    print("{what}: {log.l.get()}")
    log.l.set(List.new())
}

fn main() uses io {
    let log = Log(Ref.new(List.new()))
    {
        let a = Res(String.from("a"), log)
        let mut xs: List[Res] = List.new()
        xs.push(a)             // an implicit copy: still one value
    }
    show(log, "stored")
    {
        let a = Res(String.from("a"), log)
        let mut xs: List[Res] = List.new()
        xs.push(a)
        xs[0].name.push_str("2")   // a write: two values from here on
    }
    show(log, "stored, then written")
    {
        let a = Res(String.from("a"), log)
        let b = a.copy()       // an explicit copy: two values
    }
    show(log, "copied")
}
```

```output
stored: ["a"]
stored, then written: ["a2", "a"]
copied: ["a", "a"]
```

```eider,compile_fail=E0606
type Fd = { n: i32 }

impl Drop for Fd {
    fn drop(inout self) uses io { print("closed") }
}

fn main() {}
```

### D7. Leaving out a copy never moves a `drop`

The reads in place of V7 apply only where dropping the value read would do nothing but free
memory. A value that has a `Drop` of its own anywhere in it, or that holds a `Task`, a
`Chan`, a `Mutex`, a `Ref`, a fn value or a `dyn` value, is copied by `get` as if V7 did not
exist, and that copy is a temporary (D2). So every `drop` a program can observe runs at the
same statement and in the same order whether or not the compiler leaves copies out. Constant
tables (V7) hold no value with a `Drop`.

```eider
type Log = { l: Ref[List[String]] }
impl Copy for Log { fn copy(self) -> Log { Log(self.l) } }
type Res = { name: String, log: Log }

impl Drop for Res {
    fn drop(inout self) {
        let n = self.name.copy()
        self.log.l.update(|inout xs| xs.push(n))
    }
}

fn main() uses io {
    let log = Log(Ref.new(List.new()))
    let mut m: Map[i32, Res] = Map.new()
    m.insert(1, Res(String.from("in the map"), log))
    {
        match m.get(1) {
            Some(v) => {
                m.remove(1)    // the Map lets go; the value lives on in the temporary
                print(log.l.get())
            },
            None => {}
        }
        print(log.l.get())
    }
    print(log.l.get())         // dropped at the end of the block the get was in
}
```

```output
[]
[]
["in the map"]
```

### D8. What is never dropped

A cycle of `Ref`s (a value that holds a `Ref` leading back to itself) is never freed
(`ref_cycle` lint). What a trapped call owned is not dropped (D4). Both are leaks, outside
the memory-safety claim.

## 5. The concurrency boundary

### T1. What threads can share

Two threads share state only through the handles `Mutex[T]`, `Chan[T]` and `Task[T]`, whose
reference counts are atomic and whose contents are reached under a lock (`Mutex`), by a
queue (`Chan`) or once, at `join` (`Task`). Everything else a thread uses is its own.

### T2. A value that crosses is made the receiver's own

A value crosses to another thread at exactly these points:

| Point | Direction |
|---|---|
| the captures of the closure given to `spawn` | into the new task |
| `Mutex.new(v)`, `m.set(v)`, the result of an `update` closure, the value after a `modify` closure and that closure's result | into and out of the Mutex |
| `m.get()` | out of the Mutex |
| `c.send(v)` (`Chan.new` holds nothing yet) | into the channel; `recv` takes what `send` made |
| `t.join()` | the task's result, to the joiner |

At each of them every buffer the value reaches is made that value's alone (copied if another
holder shares it), so no reference count other than a handle's is ever reachable from two
threads. The std layer (`std/task`, `std/sync`, pools, `spawn_thread`) is built from these
points and adds none **(not re-checked: its code was not read for this page)**.

A record with its own `Drop` that crosses while another holder keeps it gets buffers of its own
like any other value, but stays the same value (D6): the two sides share an atomic count of
their copies, and the last one to go runs `drop`.

```eider
fn main() uses io, threads {
    let mut doc = List[String.from("a")]
    let c: Chan[List[String]] = Chan.new()
    c.send(doc)                // the channel gets its own value
    doc[0].push_str("!")
    doc.push(String.from("b"))
    let t = spawn(|| -> usize {
        match c.recv() {
            Some(d) => d[0].len() + d.len(),
            None => 0
        }
    })
    print(t.join())
    print(doc)
}
```

```output
2
["a!", "b"]
```

### T3. A `Ref` stays on its thread

A `Ref` is counted without atomics and accessed without a lock. A `Task[T]`, `Mutex[T]` or
`Chan[T]` whose `T` holds a `Ref` anywhere in its parts, a `Mutex.new` of such a value, a
spawned closure that returns one and a closure written at `spawn(...)` that captures one are
[E0411](errors.md#e0411). Where the type hides the `Ref` (a fn value, a `dyn` value, a
generator), the crossing traps: `a Ref can't be sent to another thread`. The accepted and
rejected examples are under C5.

```eider,compile_fail=E0411
fn main() {
    let c: Chan[Ref[i32]] = Chan.new()
}
```

```eider,trap
trait Count { fn bump(self) -> i32 }
type C = { r: Ref[i32] }
impl Count for C {
    fn bump(self) -> i32 {
        self.r.update(|inout n| { n += 1 })
        self.r.get()
    }
}

fn main() uses threads {
    let d: dyn Count = C(Ref.new(0))
    let c: Chan[dyn Count] = Chan.new()
    c.send(d)                  // the Ref is not visible in `dyn Count`
}
```

### T4. No data races

From T1 to T3: a program with no `unsafe` block and no package granted `ffi` has no data
race. Memory a thread reads or writes without a lock is reachable from that thread only (V1,
T2, T3), and shared objects are reached under their lock or through atomic operations (T1).
What is *not* excluded: deadlock, starvation, a `Mutex` value left half changed by a
contained trap (D4), and races on things outside memory (files, sockets).

This rule rests on the list of T2 being complete. `tests/safety/crossing.sh` checks that
every builtin of the compiler is classified as crossing or not and that each crossing one
makes its values unique; the proof (`proofs/Eider/Stage5.lean`) assumes the list.

### T5. Traps on other threads

A trap in a spawned task that is not inside a `Task.catch` (or one of std's catching
spawners) ends the process, like a trap on the main thread (D4).

## 6. The trusted surface

The rules above are about code written in Eider without `unsafe`. They assume the following,
and say nothing about what happens when an assumption is false.

- **U1. `extern "c"` and `unsafe`.** C is called only inside an `unsafe` block, in a package
  granted the `ffi` capability, with the types the FFI allows (E0201, E0204, E0802, E0803,
  E0814; S12). The rules assume what [the unsafe contract](unsafe-contract.md) makes the
  author of the `unsafe` block promise. The promises that carry V1, R5, R9 and T4: the
  declaration is the C signature; C reads and writes only memory it owns or was given; it
  does not keep a `str` or a byte list's pointer after it returns (the list may move, be
  shared or be dropped afterwards); it writes an `inout List[u8]` only within its length (an
  overrun of up to 64 bytes past it is detected when the call returns, nothing else is); it
  does not call back, unwind or `longjmp` into Eider and does not touch the runtime's state;
  a C function that is not thread-safe is called by one thread at a time; a C resource is
  released by exactly one holder. A record with its own `Drop` does not cross to C (E0803).
- **U2. The runtime.** `core/eider_rt.c` and `core/eider_core.c` implement buffers and their
  counts, the handles of R14 and T1, tasks, and traps. The rules assume they do what
  [the runtime reference](runtime.md) and `core/RUNTIME.md` say: in particular that a count
  reaches zero exactly when the last holder goes, that a handle's count is atomic, and that a
  trap either ends the process or returns to the innermost `Task.catch` without running
  anything else of the abandoned frames.
- **U3. The backend.** The checker inserts copies, drops and uniqueness steps into the
  program's intermediate form; the rules assume `compiler/llvm.ei`, clang and the linker
  preserve them.
- **U4. Capabilities.** `uses io`, `uses threads` and the others say what a function may do
  to the world; they neither grant nor remove access to a value. Three points touch
  ownership: `spawn` needs `threads`, so a function without it starts no thread; `drop` can
  declare no capability except `ffi` (D6), so a
  `drop` that releases a C resource is `ffi` code and outside these rules like any other;
  `Task.catch` and `Ref` need no capability.
- **U5. Compile-time evaluation.** A `comptime` value is computed by an interpreter of the
  same intermediate form (`compiler/interp.ei`); the rules assume it gives the value the
  compiled code would.

## 7. Known gaps and open questions

Found while writing this page against eiderc 0.10.5. "Accepted" means `eiderc check` prints
`ok`. None of the programs here contains `unsafe` or uses a package.

### Gap 1 (soundness bug, fixed in 0.10.6, #279): a reference used before a later operand that writes or shares its place

**Fixed in 0.10.6.** A reference is now in use until the access through it is made, so every
program below is rejected with E0308 or behaves correctly; the text below describes eiderc
0.10.5 and is kept as the record of what the rule must cover.

The checker counts a reference or alias as used at the point where its name stands in the
expression. The access through it happens later, after the other operands of the same
expression have been evaluated (R11: the place of a write is located last, an index is
evaluated before the element is read). If that expression is the reference's last use, the
reference is not live (R8) while the later operands run, so:

- a later operand that writes the place the reference points into is **not rejected**
  (R9 says E0308), and the pointer is not set again;
- a later operand that makes a copy sharing a buffer on a mutable alias's path is not
  followed by the step that makes the path the alias's own again.

The access then goes through a pointer to freed memory, to another variant's payload, or
into a buffer another value shares. With one more use of the reference after the statement,
each of these programs is rejected (E0308) or behaves correctly. Each was run with eiderc
0.10.5 on x86-64 Linux; "crash" is SIGSEGV (exit 139).

```eider,ignore
// 1a. Accepted; crash. The index expression frees what `o` points into.
type Item = { name: String, tags: List[i32] }

fn wreck(inout xs: List[Item]) -> usize {
    xs.clear()
    let mut j = 0
    while j < 50 {
        xs.push(Item(String.from("a-long-string-that-lives-on-the-heap"), List[7, 7, 7, 7]))
        j += 1
    }
    xs.clear()
    0
}

fn main() uses io {
    let mut xs = List[Item(String.from("first"), List[1, 2, 3]), Item(String.from("second"), List[4, 5, 6])]
    let o = xs[1].tags
    print(o[wreck(inout xs)])
}
```

Written without the reference, `print(xs[1].tags[wreck(inout xs)])`, the same program traps
with `index out of bounds`, as R11 says.

```eider,ignore
// 1b. Accepted; crash. The argument replaces the variant whose payload `v` aliases, and
// the push uses three integers as the pointer, length and capacity of a List.
type E = | A(List[u64]) | B(u64, u64, u64)

fn to_b(inout e: E) -> u64 {
    e = B(4096, 0, 8)
    7
}

fn main() uses io {
    let mut e = A(List[1, 2, 3])
    match e {
        A(mut v) => { v.push(to_b(inout e)) },
        B(_, _, _) => {}
    }
}
```

```eider,ignore
// 1c. Accepted; crash. `same(xs)` is a copy that shares xs's buffer; inside `f`, `l` and
// `other[0]` are the same List, which R10 promises the callee they are not.
fn same(xs: List[List[String]]) -> List[List[String]] { xs }

fn f(inout l: List[String], other: List[List[String]]) -> String {
    let o = other[0][0]
    l.clear()
    let mut i = 0
    while i < 100 {
        l.push(String.from("a-new-string-that-is-long-enough-to-be-on-the-heap"))
        i += 1
    }
    o
}

fn main() uses io {
    let mut xs = List[List[String.from("the-first-string-that-is-long-enough-to-be-on-the-heap")]]
    let mut a = xs[0]
    print(f(inout a, same(xs)))
}
```

```eider,ignore
// 1d. Accepted; prints [[1, 2, 3, 4]] twice. The copy saved before the push changes with
// it: V1 is broken without any crash.
fn stash(xs: List[List[i32]], inout saved: List[List[List[i32]]]) -> i32 {
    saved.push(xs)
    4
}

fn main() uses io {
    let mut saved: List[List[List[i32]]] = List.new()
    let mut xs = List[List[1, 2, 3]]
    let mut a = xs[0]
    a.push(stash(xs, inout saved))
    print(saved[0])
    print(xs)
}
```

These blocks are `eider,ignore` because a doc test cannot expect a crash; they are the
programs that were run. The forms tried and found to have the defect, each as the last use of
the reference with an operand that passes the root variable `inout` to a function that
empties or replaces it:

- through a mutable alias `a`: `a.push(f())`, `a.name = f()`, `a = f()`, `a[i] = f()`,
  `a[f()] = v`, `a[i] += f()`, `a.replace(f())`, `a.field.push(f())`, `g(inout a, f())`,
  `a.method(f())` with `inout self`; the same through a `mut` pattern binding;
- through a read-only reference `o`: `o[f()]`, `o.field[f()]`, also as the initialiser of a
  `let`, and through a read-only pattern binding (`A(v) => v[f()]` reads the other variant's
  payload).

Forms tried and found correct, because the operand is read as a snapshot (R11): a reference
or alias as an ordinary argument, as the read-only receiver of a declared or builtin method,
as an operand of `==`, as a tuple element, in an interpolated string, and `o.slice(f(), n)`
and `o.byte(f())`.

The shapes found in 0.8.1 and 0.10.2 (CB2 to CB4 in
[language-semantics](../../design/language-semantics.md)) were an *operand read before a
later operand*. This one is the same idea one level up: a *reference noted as used before a
later operand*. It has not been fixed and has no test in the repository. What the fix must
establish is R9 and R11 as written: a reference is in use until the access through it is
done.

### Gap 2: the sanitizer runs do not check the program's own code

`eiderc build --sanitize` (and `EIDER_CFLAGS=-fsanitize=...`) passes the sanitizer flags to
clang for the C core and for the LLVM IR the compiler emits. clang instruments an IR function
only if it carries the `sanitize_address` (or `sanitize_thread`, `sanitize_memory`)
attribute, and the compiler emits none: `eiderc emit-llvm` shows every function as
`unnamed_addr nounwind "probe-stack"="inline-asm"`. So under `--sanitize` the loads and
stores of the Eider program are not checked; only the C core, and calls into libc that the
sanitizer intercepts, are. Programs 1a to 1d above run under `--sanitize=address` with no
AddressSanitizer report (1a to 1c still crash; the report is a plain SEGV).

This matters for what memory-safety counts as evidence: "every run test under ASan+UBSan",
the sanitizer fuzzing of accepted programs, and the ThreadSanitizer run of the thread
crossing points see less than their descriptions say. Tried here: a ten-line IR file with a
use after free runs clean when built with `clang -fsanitize=address` and is reported once
`sanitize_address` is added to its function.

### Gap 3: `drop` shows which copies share (V7, D6)

V1 says a stored copy is a value of its own; D6 says a record with its own `Drop` stays one
value until a holder is written. Both are what the compiler does, and the second is
documented (`docs/compiler.md`, C8.4), but together they mean copy-on-write is observable
through `Drop`: the number of `drop` calls depends on whether any holder was written, and on
whether the value crossed a thread while shared (T2). A resource type that must be released
once per logical copy cannot rely on implicit copies. Open question: is "one value until
written" the intended rule, or should an implicit copy of such a record be a second value
(or be rejected, so that the program writes `.copy()` or shares through a handle)?

Also open under D6: a write to a shared `Drop` record runs the type's own `Copy`, which is
user code run by an implicit operation. V5 says implicit copies never run user code; that is
true of the copy and not of the later write.

### Gap 4: `swap` changes what a read-only reference reads (R9)

Case 2 of R9 exists so that a `let` name does not change value. `xs.swap(i, j)` with a live
`let o = xs[i]` is accepted, and `o` reads the other element afterwards (the example under
R9). It is deliberate (C8.49: a reference is its place) and frees nothing, but it is the one
exception to "no write may change what a live read-only reference names", and
[the memory page](memory.md#the-protection-rule) states the rule without it in its first
sentence. Open question: reject it like any overlapping write, or keep the exception and
word the rule as "except by `swap`".

### Gap 5: a `Ref` after a contained trap

A trap inside the closure of `Ref.read` or `Ref.update`, contained by `Task.catch`, leaves the
access recorded (D4). After a trapped `update` every later access to that cell traps; after a
trapped `read` every later `update` and `set` does. That is safe, and for `update` it is the
right answer (the value may be half changed), but no page says so: the concurrency reference
describes the `Mutex` (unlocked, value as left) and `std/sync`'s `Lock` (poisoned), not the
`Ref`. For `read` the lasting block is an accident of there being no unwinding. Open
question: should a `Ref` behave like the `Mutex` (released) or like `Lock` (poisoned, with a
way to reset)?

### Gap 6: temporaries

D2 says a temporary lives to the end of its block. That is what 0.10.5 does and what D7
relies on, but it is stated as a rule only on this page (the memory page mentions it for the
copy a `get` makes). A program can depend on it (a lock or a file held by a temporary is
released at the end of the block, not of the statement), so it should be either guaranteed or
changed deliberately.

### Gap 7: rules that are stricter than their reason

These are accepted consequences of how R9 and R10 compare places, listed so that nobody takes
them for bugs: two elements of one List always overlap (`f(inout xs[0], inout xs[1])` is
E0301 for any indices); a reference counts as its whole variable in R10 (`f(inout s.a, o)`
with `let o = s.b` is E0301); a non-scalar place is never read as a copy next to an `inout`
of an overlapping place (`p.add(p.name)` is E0301 where `p.add(p.x)` is accepted); and since
R8 is about later uses, adding a use far below a write can make that write an error.

### Where the documents and the compiler disagree

| Document | Says | 0.10.5 does |
|---|---|---|
| [memory](memory.md#closures-with-inout-parameters) | a named function with `inout` parameters can't be used as a fn value yet (E0304) | it can, where a fn type is expected: `let g: fn(inout i32, i32) = bump` (R6). `let g = bump` without a type is E0110 |
| [memory](memory.md#closures-capture-snapshots) | by-reference capture for `map`, `filter`, `fold`, `for_each`, `any`, `all`, `Ref.read`, `Ref.update`, `Mutex.update` | also `Mutex.modify` and `Task.catch` (C2) |
| [memory](memory.md#drop-order) | `drop` can't declare capabilities | it may declare `ffi` and nothing else (D6; the E0606 text says so) |
| [memory](memory.md#reads-that-dont-copy) | `match m.get(k) { Some(v) => ... }` "and the same with `xs.get(i)` and `b.get()`" | `xs.get(i)` and `b.get()` return the value itself, not an `Option`: there is no `Some` to match |
| memory-safety, S10 | "a closure that would capture a reference and outlive it is rejected" (E0308) | such a closure captures a copy and is accepted (C1); what E0308 rejects is a closure made *after* a write that invalidated the reference it captures |
| memory-safety, S5 | "every owned value is dropped exactly once, on every exit path" | not after a contained trap (D4), which that page lists under "outside the claim" but S5 does not mention |
| language-semantics, section 4 | "the E0308s … once per write" for references live after the write | true, with the liveness of gap 1 |

### Not covered

- **ThreadSanitizer.** T2 and T4 were not run under TSan here (this machine's TSan cannot
  follow the runtime's stack switches), and by gap 2 a TSan run would see only the C core.
- **AArch64, WebAssembly, the musl targets**: every program on this page was run on x86-64
  Linux only.
- **The generator transform** (how references live across `yield` in the state record) was
  tried with programs, not read.
- **std**: `std/sync`, `std/task`, `std/iter` and the pools were not read (T2).
- **`dyn` values** beyond the cases above (a `dyn` in a List, `inout self` through an alias);
  **`select`** and the timeout forms of `recv`; **reflection** (`x.[m](...)`).
- **The proof models** in `proofs/` were not compared with these rules.
- **Exhaustiveness.** The forms of gap 1 were found by trying programs. Neither the list of
  forms with the defect nor the list found correct is complete.
