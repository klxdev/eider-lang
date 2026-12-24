# Types

Every value has one static type, known at compile time. There are no implicit conversions
between types: an `i32` is never silently widened to an `i64`, and a `str` is never
silently turned into a `String`. This page describes every type the language has, the
built-in operations on each, and the `as` conversion.

| Kind | Types |
|---|---|
| Integers | `i16`, `i32`, `i64`, `u8`, `u16`, `u32`, `u64`, `usize` |
| Floats | `f32`, `f64` |
| Booleans | `bool` |
| Text | `str` (literals), `String` (owned, growable) |
| Unit | `()` |
| Composite | records, enums (see [Items](items.md)), tuples `(A, B)`, arrays `[T; N]` |
| Containers | `List[T]`, `Map[K, V]`, `Box[T]` |
| Functions | `fn(A, B) -> R`, `fn(inout A) -> R` |
| Prelude | `Option[T]`, `Result[T, E]`, `Ordering` |
| Handles | `Ref[T]` ([Memory model](memory.md#reft)), `Task[T]`, `Mutex[T]`, `Chan[T]` ([Concurrency](concurrency.md)) |

Type names are ordinary identifiers, not keywords: `i32`, `String` and `List` are names the
compiler knows. A type with parameters is written with square brackets: `List[i32]`,
`Map[String, List[u8]]`.

The built-in and prelude types are never written through a module: `strings.String` or
`collections.List[i32]` is E0111, with a fix that removes the qualifier.

> **Note:** There are no `i8`, `i128`, `u128` or `isize`, no `char` type and no
> `Decimal` or `BigInt`.

## Integer types

| Type | Range | C type |
|---|---|---|
| `i16` | -32768 to 32767 | `int16_t` |
| `i32` | -2147483648 to 2147483647 | `int32_t` |
| `i64` | -9223372036854775808 to 9223372036854775807 | `int64_t` |
| `u8` | 0 to 255 | `uint8_t` |
| `u16` | 0 to 65535 | `uint16_t` |
| `u32` | 0 to 4294967295 | `uint32_t` |
| `u64` | 0 to 18446744073709551615 | `uint64_t` |
| `usize` | 0 to 18446744073709551615 | `uint64_t` (64 bits on every target) |

`usize` is the type of lengths and indices: `len()` returns a `usize` and `xs[i]` needs
`i: usize`.

### Limits of the numeric types

Every numeric type has its limits as [constants](items.md#constants-of-a-type):

| Types | Constants |
|---|---|
| `i16` `i32` `i64` `u8` `u16` `u32` `u64` `usize` | `MIN`, `MAX`, `BITS` |
| `f32` `f64` | `MIN`, `MAX`, `MIN_POSITIVE`, `EPSILON`, `INFINITY`, `NEG_INFINITY`, `NAN` |

```eider
const NO_LIMIT: u32 = u32.MAX

fn shown(limit: u32) -> String {
    match limit {
        0 => String.from("nothing")
        u32.MAX => String.from("no limit")
        n => "{n}"
    }
}

fn main() uses io {
    print(shown(NO_LIMIT))
    print(shown(20))
    print("{i64.MIN} {u8.MAX} {f64.EPSILON}")
    let x: u32 = 1
    print(x << (u32.BITS - 1))
}
```

```output
no limit
20
-9223372036854775808 255 2.220446049250313e-16
2147483648
```

- Each constant has the type it is read from, `BITS` too, since the count of a shift has the type of
  the shifted value: `u8.BITS` is the `u8` 8.
- A float's `MIN` is its most negative finite value, `-MAX`; the smallest positive normal value is
  `MIN_POSITIVE`. `EPSILON` is the distance from 1.0 to the next value. `NAN` is a quiet NaN, equal
  to nothing, itself included: test with `x.is_nan()`.
- The integers' limits can be [patterns](patterns.md); no float can, so `f64.NAN` in a pattern is
  E0401.
- They need no import and can't be declared again (`impl u32 { const MAX ... }` is E0107). A
  variable, constant or import named `u32` hides them, as it hides the type's functions.

### Integer literals

An integer literal has no suffix; its type comes from where it is used:

1. the expected type, when there is one: the annotation of a `let`, the parameter type of a
   call, the field type of a constructor, the return type, the target of `as`;
2. otherwise, as an operand of a binary operator, the type of the other operand;
3. otherwise `i32`.

A literal that doesn't fit the type it gets is an error (E0501), not a wrap:

```eider
fn main() uses io {
    let a = 7               // i32
    let b: u8 = 200         // u8 from the annotation
    let c: u64 = 1 << 40    // both operands u64
    let n: usize = 3
    let d = n + 1           // 1 takes n's type, usize
    print(a)
    print(b)
    print(c)
    print(d)
}
```

```output
7
200
1099511627776
4
```

```eider,compile_fail=E0501
fn main() uses io {
    let big = 3000000000    // doesn't fit in i32
    print(big)
}
```

Hexadecimal and `_` separators are described in [Lexical structure](lexical.md).

### Arithmetic and overflow

The operators are listed in [Expressions](expressions.md). Both operands of a binary
arithmetic, bitwise or comparison operator must have the same type (E0401 otherwise, with a
help suggesting `as`).

Arithmetic is checked in every build, debug and release alike:

- `+`, `-`, `*` trap with `integer overflow in +` (`-`, `*`) when the exact result doesn't
  fit the type.
- `/` truncates toward zero; `%` has the sign of the left operand. Both trap on a zero
  divisor (`division by zero`, `remainder by zero`) and, for signed types, on `MIN / -1`
  and `MIN % -1` (`integer overflow in /`, `%`).
- Unary `-` exists only for signed types (E0401 on an unsigned one) and traps on `MIN`
  (`integer overflow in negation`).
- `+%`, `-%`, `*%` wrap: the result is the exact result modulo 2^bits, in two's complement.
  There is no wrapping division and no compound form `+%=`.
- Bitwise `&`, `|`, `^`, `~` act on the two's-complement bits and never trap. `<<` drops the
  bits shifted out (it doesn't trap on them); `>>` is arithmetic (sign-filling) on signed
  types and logical on unsigned ones. A shift count must be at least 0 and less than the
  width in bits; otherwise it traps (`shift count out of range`). The count has the same
  type as the shifted value.

When every operand is a constant, the operation is folded at compile time, and an overflow,
a zero divisor or a bad shift count is a compile error instead (E0501, E0502, E0505).

```eider
fn main() uses io {
    let a: u8 = 250
    print(a +% 10)      // 260 mod 256
    let b: i32 = -7
    print(b / 2)
    print(b % 2)
    print(b >> 1)       // arithmetic shift
    print(~b)
}
```

```output
4
-3
-1
-4
6
```

```eider,trap
fn main() uses io {
    let a: u8 = 3
    let b: u8 = 5
    print(a - b)        // integer overflow in -
}
```

See [Runtime behaviour](runtime.md#traps) for what a trap does.

### Checked arithmetic

`import std.checked` adds methods that return an `Option` where the operator would trap,
for every integer type: `a.checked_add(b)`, `checked_sub`, `checked_mul`, `checked_div`,
`checked_rem` (`None` for a zero divisor, and for `MIN / -1` and `MIN % -1` of a signed
type), and `checked_neg` for the signed types (`None` for `MIN`). A service can validate
an untrusted number with them instead of a hand-written bounds test.

The same import adds the wrapping family, the methods for `+%`, `-%` and `*%`:
`a.wrapping_add(b)`, `wrapping_sub`, `wrapping_mul` and `wrapping_neg` (the result modulo
2^bits). A generator or a hash that overflows on purpose uses them or the operators.

```eider
import std.checked

fn main() uses io {
    let a: i32 = 2147483647
    print(a.checked_add(1))
    print(a.checked_sub(1))
    let n: u8 = 200
    print(n.checked_mul(2))
    print(n.checked_div(0))
    print((7 as i64).checked_div(2))
}
```

```output
None
Some(2147483646)
None
None
Some(3)
```

### Comparison

All integer types have `==`, `!=`, `<`, `<=`, `>`, `>=`, by value. Comparisons don't chain:
`a < b < c` compares a `bool` with `c` and is E0401.

## Floating point: `f32` and `f64`

`f64` is IEEE 754 binary64 (a double) and `f32` binary32 (a float). They are values like any
other: an overflow is an infinity, `0.0 / 0.0` is a NaN, and nothing traps.
The sign and the payload bits of a NaN that an operation or a `std/math` function
produces are unspecified, as in IEEE 754: they can differ between a debug and a release
build, between targets and between compiler versions. They show only in `to_bits` and in what is
built on it, such as `total_cmp`, which orders NaNs by them. Code that writes floats as bits and needs
the same bytes everywhere writes one fixed NaN when `x.is_nan()`. A float literal has
a fraction (`1.5`), an exponent (`1e-3`, `2E10`) or a suffix (`2.5f32`, `7f64`); `_` may
separate digits. Without a suffix it has the expected type when that is a float, else `f64`.
`1.` is an integer followed by a dot (`3.max(4)`), and in `t.0.1` the `0` and `1` are tuple
fields. A literal too large for its type is E0501. An integer literal where a float is wanted
is E0401 (`let x: f64 = 1` needs `1.0`): there is no mixing of integers, `f32` and `f64`
without `as`.

The operators are `+ - * / %` (`%` is `fmod`: the sign of the left operand), unary `-`, and
`== != < <= > >=`. They are IEEE's: a comparison with a NaN is false (`!=` is true), `NaN`
is not equal to itself, and `0.0 == -0.0`. There are no `+%`, bitwise or shift operators on
floats.

```eider
fn main() uses io {
    let a = 0.1 + 0.2
    print(a)
    print(a == 0.3)
    let third: f32 = 1.0 / 3.0
    print(third)
    print(third as f64)
    print(1.0 / 0.0)
    print(-1.0 / 0.0)
    let nan = 0.0 / 0.0
    print(nan)
    print(nan == nan)
    print(nan < 1.0 || nan >= 1.0)
    print(0.0 == -0.0)
    print(-0.0)
}
```

```output
0.30000000000000004
false
0.33333334
0.3333333432674408
inf
-inf
NaN
false
false
true
-0.0
```

**Text.** `print`, `Show` and interpolation write the shortest digits that read back as the
same float, in decimal and never in the locale's form: `0.1`, `100.0`, `123456.789`, `1e16`,
`1.5e-7` (positional from `0.00001` up to below `1e16`, always with a point), `NaN`, `inf`,
`-inf`, `-0.0`. `{x:.2}` in a string literal writes the exact value rounded half to even to 2
places, and takes the width, fill, alignment, `+` and `0` flags of the integers
([Lexical structure](lexical.md#string-literals)): `{x:08.2}`, `{x:+.0}`. `std/strings`
parses (`parse_f64`, `parse_f32`: exact, the nearest float; see [the standard library](../../std.md)).

**Equality and order.** Floats have `Eq` (the IEEE `==`), `Copy`, `Show` and `Default`
(`0.0`), and no `Ord` and no `Hash`: `<` works on two floats, but a `List[f64]` can't be
`sort`ed, a float can't be a `Map` key (E0701), and a record that holds one has `==` but no
derived order (E0401, the help says why). Use `a.total_cmp(b)` (a total order: `-NaN`, `-inf`,
...,`-0.0`, `0.0`, ..., `inf`, `NaN`) with `sort_by`, or key by `x.to_bits()`. A float can't
be a pattern, whether a literal (E0001) or a constant (E0401): `NaN != NaN` makes a match on one
unsound, so compare with `==` or a range check in an `if`. A `const` of a float type must be
a literal, possibly negated (E0504); nothing is folded at compile time, and `comptime`
refuses floats (E0807).

**Conversions.** See [Conversions: `as`](#conversions-as). `std/math` (`import std.math`)
has the functions as methods (`x.sqrt()`, `a.max(b)`, `y.atan2(x)`, `f64.from_bits(b)`) and
the constants (`math.PI`); `min` and `max` ignore a NaN operand. Its `math.MAX`, `math.MAX_F32` and
the like are the [limits](#limits-of-the-numeric-types) `f64.MAX` and `f32.MAX` under older names.

```eider
import std.math
import std.sort

fn main() uses io {
    let n = 7
    let avg = (n as f64) / 2.0
    print(avg)
    print(avg as i32)
    print(-2.9 as i32)
    print(2.5.round())
    print(2.0.sqrt())
    print(2.0.pow(0.5) == 2.0.sqrt())
    let x = 3.14159265
    print("{x:.2} [{x:8.3}] [{x:<8.1}] [{x:+.0}] [{x:08.2}]")
    print((1e20).to_i32())
    print((12.9).to_i32())
    let mut xs = [3.5, -1.0, 2.25]
    let mut best = xs[0].copy()
    for v in xs { best = best.max(v) }
    print(best)
    let mut ys: List[f64] = List.new()
    ys.push(2.5)
    ys.push(-1.0)
    ys.push(0.5)
    let sorted = sort.sort_by(ys, |a: f64, b: f64| -> Ordering a.total_cmp(b))
    print(sorted)
    print(ys.sum())
}
```

```output
3.5
3
-2
3.0
1.4142135623730951
true
3.14 [   3.142] [3.1     ] [+3] [00003.14]
None
Some(12)
3.5
[-1.0, 0.5, 2.5]
2.0
```

`xs.sum()` on a `List[f64]` adds from the left.

## `bool`

`true` and `false`. The operators are `!`, `&&` and `||` (short-circuiting) and the
comparisons; `false < true`. Conditions of `if`, `while` and `assert` must be `bool`: there
is no truthiness. `bool` doesn't convert to an integer with `as` (E0401); write
`if b { 1 } else { 0 }`.

## Text: `str` and `String`

Both hold UTF-8 text without NUL bytes.

- `str` is the type of string literals. It is an immutable, NUL-terminated C string
  (`const char *`), cheap to pass around. Its length is computed when asked for (O(n)).
- `String` is owned, growable text with a length and a capacity, copied on write (see
  [Copy-on-write](memory.md#copy-on-write)).

A `str` is not a `String`: `let s: String = "x"` is E0401. Convert with `String.from("x")`
or `"x".to_string()`.

**A String is always valid UTF-8 and never contains a NUL byte.** Every operation keeps
that true: `String.from_bytes` checks the bytes, `slice` only cuts at character boundaries,
`push_byte` only appends ASCII, and string literals can't contain NUL (see
[Lexical structure](lexical.md#string-literals)). Bytes that may include 0 belong in a
`List[u8]`.

Methods (`s` a `String`, `t` a `str`; byte offsets are `usize`):

| Call | Type | On | Does |
|---|---|---|---|
| `String.from(t)` | `String` | | a new String from a str |
| `String.from_int(n)` | `String` | | decimal text of an `i64` |
| `String.from_bytes(bytes)` | `Result[String, usize]` | | `bytes: List[u8]`; `Err(i)` is the offset of the first byte that isn't valid UTF-8 or is 0 |
| `x.len()`, `len(x)` | `usize` | both | length in bytes |
| `x.is_empty()` | `bool` | both | |
| `x.byte(i)` | `u8` | both | byte i; traps `index out of bounds` |
| `x.slice(a, b)` | `String` | both | bytes a to b (exclusive) as a new String; traps `slice out of bounds` unless `a <= b <= len`, `slice not on a character boundary` inside a UTF-8 sequence |
| `x.bytes()` | `List[u8]` | both | a copy of the bytes |
| `x.to_string()` | `String` | both | (the `Show` text: the text itself) |
| `s.push_str(t)` | `()` | String | appends a `str` |
| `s.append(u)` | `()` | String | appends a `String` |
| `s.push_byte(b)` | `()` | String | appends an ASCII byte (1 to 127); traps otherwise, E0506 for a constant |

The mutating methods need a writable place (a `let mut` variable, a field of one, an
`inout` parameter; E0303 otherwise). There is no `+` on text (E0401): build text with
`push_str` and `append`, or std's [strings](api:std/strings) and [fmt](api:std/fmt).

`==` and `!=` compare the bytes; `<`, `<=`, `>`, `>=` compare bytes lexicographically,
which for UTF-8 is Unicode scalar value order. Both operands have the same type: compare a
`str` with a `String` by converting one.

```eider
fn main() uses io {
    let mut s = String.from("caf")
    s.push_str("\u{e9}")
    s.push_byte(33)
    print(s)
    print(s.len())
    print(s.byte(0))
    print(s.slice(0, 3))
    print("abc" < "abd")
    print(s == String.from("café!"))
    match String.from_bytes(s.bytes()) {
        Ok(t) => print(t)
        Err(at) => print(at)
    }
}
```

```output
café!
6
99
caf
true
true
café!
```

```eider,trap
fn main() uses io {
    let s = String.from("é")
    print(s.slice(0, 1))    // inside the two bytes of é
}
```

## The unit type `()`

`()` is the type with one value, also written `()`. A function without `->` returns `()`;
`return` and `return ()` are the same. `()` is a value where a type parameter needs one:
`Ok(())`, `Some(())`, `Result[(), E]`, `Task[()]`.

`()` is not an ordinary value type, though: a `let` can't bind it (`cannot bind a value of
type ()`, E0401), a parameter can't have it (E0111), and `List[()]` or `Box[()]` are
refused. Two `()` values can't be compared directly (E0401).

```eider
fn check(n: i32) -> Result[(), String] {
    if n < 0 { return Err(String.from("negative")) }
    Ok(())
}

fn main() uses io {
    print(check(1))
    print(check(-1))
}
```

```output
Ok(())
Err("negative")
```

## Tuples

`(A, B, ...)` groups values of fixed types. A one-element tuple is written `(A,)` (type and
value); `(A)` is just `A` in parentheses. Elements are read with `.0`, `.1`, ...; an index
past the end is E0113. Tuples are taken apart with patterns (`let (a, b) = t`, see
[Patterns](patterns.md)).

```eider
fn divmod(a: i32, b: i32) -> (i32, i32) { (a / b, a % b) }

fn main() uses io {
    let t = divmod(17, 5)
    print(t.0)
    let (q, r) = t
    print(q * 5 + r)
    print((5,))
    print((1, "one", true))
}
```

```output
3
17
(5,)
(1, "one", true)
```

## Arrays

`[T; N]` is a fixed-size sequence of N values of type T, stored inline (copied by value).
N is an integer literal, at least 1 (E0111 for 0). Array literals are `[a, b, c]` and
`[x; N]` (N copies of x; x can't own heap memory, E0401). An array literal is never a
`List`: `let l: List[i32] = [1, 2]` is E0401; write the List literal `List[1, 2]`
(see [Expressions](expressions.md#literals)).

Indexing `a[i]` needs `i: usize` and is bounds-checked: a constant index out of range is
E0503, a variable one traps `index out of bounds`. Elements of a writable array can be
assigned (`a[i] = v`). `len(a)` gives N (arrays have no methods besides the trait ones: no `.len()`). `for x in a` iterates the elements.
Arrays have none of the List methods (`push`, `map`, `fold`, ...).

```eider
fn main() uses io {
    let mut a = [10, 20, 30]
    a[0] = 5
    print(a)
    print(len(a))
    let z: [u8; 4] = [0; 4]
    print(z)
}
```

```output
[5, 20, 30]
3
[0, 0, 0, 0]
```

## `List[T]`

A growable sequence, stored on the heap and copied on write. `List.new()` makes an empty
List; its element type must be known from the context (E0409 otherwise). Indexing `xs[i]`
(`i: usize`) is bounds-checked at run time; elements of a writable List can be assigned.

| Call | Type | Does |
|---|---|---|
| `List.new()` | `List[T]` | an empty List (needs an annotation or another use that fixes T) |
| `xs.len()`, `len(xs)` | `usize` | |
| `xs.is_empty()` | `bool` | |
| `xs.get(i)` | `T` | a copy of element i (traps out of bounds), the same as `xs[i]` |
| `xs.contains(x)` | `bool` | needs `T: Eq` |
| `xs.push(x)` | `()` | appends |
| `xs.pop()` | `Option[T]` | removes the last element |
| `xs.clear()` | `()` | removes every element |
| `xs.insert(i, x)` | `()` | puts `x` at index `i`, moving the rest up; `i <= len` (traps otherwise) |
| `xs.remove(i)` | `T` | takes out and returns element `i`, moving the rest down; `i < len` (traps otherwise) |
| `xs.truncate(n)` | `()` | drops the elements from index `n` on (nothing if `n >= len`) |
| `xs.remove_range(a, b)` | `()` | drops the elements `a` up to `b`, moving the rest down; `a <= b <= len` |
| `xs.extend(ys)` | `()` | appends a copy of the elements of the List `ys` (`xs.extend(xs)` doubles it) |
| `xs.swap(i, j)` | `()` | exchanges elements `i` and `j` |
| `xs.slice(a, b)` | `List[T]` | a new List of the elements `a` up to `b`; `a <= b <= len` |
| `List.filled(x, n)` | `List[T]` | `n` copies of `x` |
| `xs.map(f)` | `List[U]` | `f: fn(T) -> U` |
| `xs.filter(f)` | `List[T]` | `f: fn(T) -> bool` |
| `xs.for_each(f)` | `()` | `f: fn(T)` |
| `xs.any(f)`, `xs.all(f)` | `bool` | `f: fn(T) -> bool` |
| `xs.fold(init, f)` | `A` | `f: fn(A, T) -> A` |
| `xs.sum()` | `T` | integers (traps on overflow) or floats |

`push`, `pop`, `clear`, `insert`, `remove`, `truncate`, `remove_range`, `extend` and `swap` need a
writable place; `insert`, `remove`, `truncate`, `remove_range` and `extend` resize, so they
are not allowed while a reference into the List is alive (E0308; `swap` exchanges elements
and is). They change the List in place: a List shared with another (a copy, a `let` of it) gets
a buffer of its own first, and the other keeps its elements. `slice` copies the range; it is
not a view that shares the buffer (docs/decisions.md C800). Two Lists are equal when they have equal
elements in the same order; Lists compare lexicographically, then by length; they print as
`[1, 2]`. Sorting is in std ([sort](api:std/sort)), as are other
collections ([deque](api:std/deque), [set](api:std/set), [heap](api:std/heap)). To filter and
transform without building a List at each step, see lazy sequences ([iter](api:std/iter)).

```eider
fn main() uses io {
    let mut xs: List[i32] = List.new()
    xs.push(3)
    xs.push(4)
    xs.push(5)
    print(xs.map(|x| x * 2))
    print(xs.filter(|x| x > 3))
    print(xs.fold(0, |acc, x| acc + x))
    print(xs.pop())
    print(xs)
}
```

```output
[6, 8, 10]
[4, 5]
12
Some(5)
[3, 4]
```

## `Map[K, V]`

A hash table from keys to values, on the heap and copied on write. The key type must have
`Hash` and `Eq` (E0701 otherwise): integers, `bool`, `str`, `String`, and records, enums,
tuples, arrays and Lists made of them. Maps, fn values, handles and `Ref`s can't be keys.

| Call | Type | Does |
|---|---|---|
| `Map.new()` | `Map[K, V]` | an empty Map with a hash key of its own (needs an annotation) |
| `Map.deterministic()` | `Map[K, V]` | an empty Map with the fixed key, for reproducible order in tests |
| `m.len()`, `len(m)`; `m.is_empty()` | `usize`; `bool` | |
| `m.insert(k, v)` | `()` | adds or replaces |
| `m.get(k)` | `Option[V]` | a copy of the value |
| `m.contains(k)` | `bool` | |
| `m.remove(k)` | `bool` | whether the key was there |
| `m.keys()`, `m.values()`, `m.entries()` | `List[K]`, `List[V]`, `List[(K, V)]` | copies |

`for (k, v) in m` iterates the pairs (see [Statements](statements.md#for)). Keys, values,
entries, `for` and printing all visit the pairs in one order: the order of the table's
slots. That order is **unspecified**: every Map hashes its keys with SipHash-1-3 under a key
of its own made from the operating system's randomness when its first entry goes in, so two
Maps with the same entries list them differently, and one program lists them differently on
each run (a service that puts client data in a Map can't be made to collide on purpose). It is
neither sorted nor insertion order; sort the keys when the order matters. For tests that
compare an order, `Map.deterministic()` makes a Map with a fixed key: the same history of
inserts and removes gives the same order on every run (and an attacker who knows the key can
collide it: don't use it for client data). Two Maps are equal when they have the same keys
with equal values, whatever their order. Maps have no `<` and no hash.

Values in a Map are not places: `m.get(k)` returns a copy, and the way to change a value is
`m.insert(k, new)`.

```eider
fn main() uses io {
    let mut ages: Map[String, i32] = Map.new()
    ages.insert(String.from("ada"), 36)
    print(ages.get(String.from("ada")))
    print(ages.get(String.from("bob")))
    print(ages.contains(String.from("ada")))
    print(ages.remove(String.from("ada")))
    print(ages.len())
}
```

```output
Some(36)
None
true
true
0
```

## `Box[T]`

A single value on the heap, copied on write. Its use is recursive types: a record can't
contain itself by value (E0108), but it can contain a `Box` of itself, or a `List` or
`Option[Box[...]]`.

| Call | Type | Does |
|---|---|---|
| `Box.new(v)` | `Box[T]` | |
| `b.get()` | `T` | a copy of the contents |
| `b.set(v)` | `()` | replaces the contents (needs a writable place) |

Box compares, hashes and prints by its contents (`Box(6)`).

```eider
type Node = { value: i32, next: Option[Box[Node]] }

fn sum(n: Node) -> i32 {
    match n.next {
        Some(b) => n.value + sum(b.get())
        None => n.value
    }
}

fn main() uses io {
    let list = Node(1, Some(Box.new(Node(2, Some(Box.new(Node(3, None)))))))
    print(sum(list))
}
```

```output
6
```

## Function types

`fn(A, B) -> R` is the type of a function value taking an A and a B and returning an R;
`fn(A)` returns `()`. Named functions and closures (see
[Expressions](expressions.md#closures)) are function values. A parameter of a fn type may be
`inout` (`fn(inout List[i32])`): a closure written `|inout xs| ...` and a named function
with an `inout` parameter in that position are such values.

A fn type can list the capabilities calling it needs, `fn(A) -> R uses io + fs`, and a
generic function can be polymorphic over them; see
[Capabilities](capabilities.md#function-types-and-capability-parameters).

Function values can be copied, stored and passed, but have no `==`, order, hash or text
(E0401).

```eider
fn twice(f: fn(i32) -> i32, x: i32) -> i32 { f(f(x)) }
fn inc(x: i32) -> i32 { x + 1 }

fn main() uses io {
    print(twice(inc, 1))
    print(twice(|x| x * 3, 1))
    let add: fn(inout i32, i32) = |inout n, k| { n += k }
    let mut total = 1
    add(inout total, 41)
    print(total)
}
```

```output
3
9
42
```

## `Option[T]` and `Result[T, E]`

The prelude ([core/prelude.ei](../../../core/prelude.ei)) defines them as ordinary generic
enums:

```eider,ignore
type Option[T] = | Some(value: T) | None
type Result[T, E] = | Ok(value: T) | Err(error: E)
```

(Shown, not tested: it is the prelude's own text, which a program can't redefine.)

`Some`, `None`, `Ok` and `Err` are in scope everywhere. There is no `null` (`null` is
reserved, E0402): absence is `None`. `None` alone needs its type from the context (E0409).
`?` returns early from a function on `None` or `Err` (see [Expressions](expressions.md#the-question-mark-operator)).

| Method | Option[T] | Result[T, E] |
|---|---|---|
| `is_some()` / `is_none()` | `bool` | |
| `is_ok()` / `is_err()` | | `bool` |
| `unwrap()` | `T`, traps on None | `T`, traps on Err |
| `unwrap_or(d)` | `T` | `T` |
| `map(f)` | `Option[U]` | `Result[U, E]` |
| `and_then(f)` | `f: fn(T) -> Option[U]` | `f: fn(T) -> Result[U, E]` |
| `ok_or(e)` | `Result[T, E]` | |
| `map_err(f)` | | `Result[T, F]` |
| `ok()` | | `Option[T]` |

std/error adds `.context(...)` and `.with_context(...)` ([error](api:std/error); see
[Traits](traits.md)).

```eider
fn half(n: i32) -> Option[i32] {
    if n % 2 == 0 { Some(n / 2) } else { None }
}

fn main() uses io {
    print(half(8))
    print(half(7).unwrap_or(0))
    print(half(8).map(|x| x + 1))
    let r: Result[i32, str] = half(3).ok_or("odd")
    print(r)
}
```

```output
Some(4)
0
Some(5)
Err("odd")
```

## `Ordering`

`type Ordering = | Less | Equal | Greater`, from the prelude; `x.compare(y)` returns one
for any type with `Ord`. See [Traits](traits.md#eq-ord-and-ordering).

## Handles

`Ref[T]`, `Task[T]`, `Mutex[T]` and `Chan[T]` are handles: copying one gives another holder
of the same object, which lives until the last holder goes. `Ref[T]` is described in
[Memory model](memory.md#reft), the thread types in [Concurrency](concurrency.md). Handles
have no `==`, order, hash or text (E0401).

## Type aliases

`type Name = T` (and `type Name[A, B] = T`) gives another name to a type. The alias is
transparent: `Name` and `T` are the same type everywhere, and messages name the type
itself.

- The right side is any type except a record body `{ ... }` or variants `| ...`, which
  declare new types instead (see [Items](items.md)).
- An alias names a type only: it is not a constructor and brings no variant names, and an
  `impl` can't name it (E0111).
- An alias can't refer to itself, directly or through other aliases (E0111); recursion
  through a record or enum is fine.
- Type parameters of an alias take no bounds; a generic alias is checked where it is used.
- `pub type` exports an alias like any type.

```eider
type Id = u64
type Pair[T] = (T, T)
type Handler = fn(i32) -> i32

fn first[T](p: Pair[T]) -> T { p.0 }

fn main() uses io {
    let a: Id = 5
    let b: u64 = a + 1      // the same type
    let h: Handler = |x| x * 2
    print(b)
    print(first((3, 4)))
    print(h(21))
}
```

```output
6
3
42
```

## Distinct types

`type Name = distinct T` declares a new type with the representation and operations of an
integer or float type `T`, which mixes with nothing else. Use it for units, identifiers and
money: values that are numbers underneath but must not be confused.

```eider
type Metres = distinct i64
type Feet = distinct i64

impl Metres {
    fn to_feet(self) -> Feet { (self as i64 * 3281 / 1000) as Feet }
}

fn area(w: Metres, h: Metres) -> Metres { w * h }

fn main() uses io {
    let w: Metres = 4          // a literal takes the type
    let h = w + 2              // the base type's operators, with itself
    print(area(w, h))
    print(w.to_feet())
    print(h > w)
}
```

```output
24
13
true
```

- **It is its own type.** `Metres` is not `i64` and not `Feet`: passing one for the other,
  or adding the two, is E0401. Convert with `as`, which works between a distinct type and any
  numeric type exactly as between the base types.
- **It keeps the base type's behaviour**: literals, arithmetic and comparison with itself,
  overflow and division checks, `==`, ordering, hashing (so it is a `Map` key), copying, and
  printing as its number.
- **It has its own methods and trait impls.** `impl Metres { ... }` and
  `impl Unit for Metres { ... }` are allowed, in the package that declares the type. An impl
  for the base type does not apply to it: implement the trait for the distinct type (for
  `Serialize`, one line that converts with `as`).
- **Only numbers.** The base is an integer or float type (E0111 otherwise), and a distinct
  type has no type parameters. Wrap any other type in a record of one field.

```eider,compile_fail=E0401
type Metres = distinct i64
type Feet = distinct i64

fn main() uses io {
    let m: Metres = 3
    let f: Feet = m
    print(f)
}
```

## Range types

`type Name = distinct T range lo..=hi` is a distinct integer type whose values lie between `lo`
and `hi`, both included. The compiler checks what it can see and makes the program check the
rest, so a value of the type is always in its range, with no check on every operation.

```eider
type Port = distinct u16 range 1..=65535
type Percent = distinct i32 range 0..=100

const HTTP: Port = 80

fn listen(p: Port) -> String { "listening on {p}" }

fn main() uses io {
    print(listen(HTTP))
    let asked: u16 = 0
    match Port.try_from(asked) {      // a value from outside is checked once, here
        Some(p) => print(listen(p))
        None => print("no such port")
    }
    let next = HTTP + 1                // arithmetic gives the base type: a u16
    print(next)
    print(Percent.try_from(250))
}
```

```output
listening on 80
no such port
81
None
```

- **Constants are checked when compiled.** A literal or constant expression where the type is
  expected must be in the range (E0501): `let p: Port = 0` does not compile. `70 as Port` is
  checked the same way.
- **Other values go through `try_from`.** `Port.try_from(x)` takes a value of the base type and
  gives `Some(port)` when it is in the range, `None` otherwise. `x as Port` with an `x` that
  isn't a constant is E0401: `as` has no way to say "out of range" but a trap.
- **Arithmetic gives the base type.** `p + 1`, `-p`, `p * q` are values of `u16` here, since
  the result may leave the range; turn one back with `try_from`. The compound operators
  (`p += 1`) are E0401 for the same reason. A ranged value compares with its own type and with
  its base type, and a literal beside it is a literal of the base type (`p == 0` compiles, and
  is false).
- **To the base type, freely.** `p as u16`, or any other numeric type, as for a distinct type.
- **`Default` only with 0 in the range.** `Percent.default()` is 0; `Port` has no default
  (E0601), and neither has a record with a `Port` field unless it has its own `impl Default`.
- **Not across C.** An `extern "c"` function can't return one and an `export` can't take one
  (E0803): C isn't held to the range. Use the base type and `try_from`.
- The bounds are integer literals (each may be negative) that fit the base type, the smaller
  first (E0111 otherwise). Only integer types have ranges.

Everything else is as for a [distinct type](#distinct-types): its own methods and impls,
`Map` keys, printing as its number.

```eider,compile_fail=E0501
type Port = distinct u16 range 1..=65535

fn main() uses io {
    let p: Port = 0
    print(p)
}
```

## Conversions: `as`

`e as T` converts a number to another numeric type: integers, `f32` and `f64`. It is the
only conversion operator, and it converts numbers only: `bool`, text and every other type are
refused (E0401).

Between integers the conversion is checked: when the value doesn't fit in T it traps with
`integer conversion out of range` (exit 101). It never truncates or reinterprets bits; for that use
the bitwise operators (`(x & 255) as u8`). A constant that doesn't fit is a compile error
(E0501). A literal operand takes T as its type (`255 as u8`).

Between floats and integers: an integer becomes the nearest float (exact up to 2^24 for `f32`
and 2^53 for `f64`, rounded to nearest even beyond); a float becomes an integer by truncating
toward zero, and traps with `float conversion out of range` when it is a NaN or doesn't fit
the type (there is no saturation and no undefined behaviour; `x.to_i32()` and the like in
`std/math` return `None` instead). `f64` to `f32` rounds (an overflow is an infinity) and `f32`
to `f64` is exact. An integer literal converted to a float is an `i32`, `i64` or `u64` by its
size.

`as` binds tighter than the binary operators and looser than unary operators:
`-x as i64` is `(-x) as i64`, and `a + b as u64` is `a + (b as u64)`.

```eider
fn main() uses io {
    let n: usize = 7
    let small = n as u32
    let neg: i64 = -1
    print(small)
    print(neg as i32)
    print(255 as u8)
}
```

```output
7
-1
255
```

```eider,trap
fn main() uses io {
    let neg: i32 = -1
    print(neg as u32)       // integer conversion out of range
}
```

## Type inference

Types are inferred locally, from initializers and from the expected type:

- a `let` without an annotation takes its initializer's type;
- generic functions infer their type arguments from the expected type (also through a `?`
  applied to the call), the receiver and the arguments, in that order (see [Traits and
  generics](traits.md#inference)); `f[T](x)` writes them out;
- closure parameters take their types from the fn type the closure is passed as;
- `List.new()`, `Map.new()`, `Chan.new()`, `None` and `T.default()` need an expected type.

When a type can't be inferred, the error is E0409, usually with an example annotation in
its help:

```eider,compile_fail=E0409
fn main() uses io {
    let xs = List.new()
    print(len(xs))
}
```
