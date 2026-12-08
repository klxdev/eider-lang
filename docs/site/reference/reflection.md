# Comptime reflection

Reflection lets generic code look at a type's fields, variants, methods and
[attributes](attributes.md) while the compiler specializes it, and generate code from them:
a JSON codec, a schema, a pretty-printer, written once for every record. It is typed and
read-only. A reflected field is not a string to look up: `x.[f]` is a typed access that the
compiler checks like `x.name`. Nothing is generated as text, so the code is ordinary Eider
that the checker, the analyzer and the backends already understand.

```text
stmt     = ... | "comptime" "for" IDENT "in" ("fields" | "variants" | "methods") "(" type ")" block
expr     = ... | "comptime" if_expr
             | expr ".[" IDENT "]"
             | expr ".[" IDENT "]" "(" args ")"
             | ("attr" | "has_attr") "[" type "]" "(" type ")"
argument = ... | "comptime" "for" IDENT "in" "fields" "(" type ")" block
```

## Going over fields and variants

`comptime for f in fields(T) { ... }` checks its body once per field of record type `T`, in
declaration order, with `f` naming that field. `comptime for v in variants(T)` does the same
per variant of enum `T`, and `fields(v)` inside it goes over the payload fields of the
variant `v` names. `T` may be a concrete type or a type parameter: a generic function is
specialized per type it is called with, and its reflection is resolved per specialization,
so every type parameter is a comptime one.

```eider
type Point = { x: i64, y: i64, label: String }

fn describe[T](x: T) uses io {
    comptime for f in fields(T) {
        print(f.name)
    }
}

fn main() uses io {
    describe(Point(1, 2, String.from("p")))
}
```

```output
x
y
label
```

What a reflected name gives:

| Expression | Value |
|---|---|
| `f.name` | the field's name, a `str` (a positional payload field: its index, `"0"`) |
| `f.index` | its position, a `usize` |
| `x.[f]` | field f of x: a place of the field's type (read it, assign it, pass it `inout`) |
| `v.name`, `v.index` | the variant's name and position |
| `v.matches(x)` | whether enum value x is variant v |
| `v(...)` | variant v, built from its payload |
| `attr[A](f)` | the values of attribute A on f, as a value of A's record type (the declared defaults when f doesn't have it) |
| `has_attr[A](f)` | whether f has attribute A |

`attr[A]` and `has_attr[A]` also take a type (`attr[json](T)`) for the attributes on its
declaration. A reflected name exists only while the compiler checks the body: using `f`
itself as a value is E0831. `x.[f]` with x of another type than f's record is E0830, and so
is `fields(...)` of something that isn't a record or a variant, or `variants(...)` of
something that isn't an enum. A payload field read with `x.[f]` from a value of another
variant is a trap, not a read of the wrong payload; test `v.matches(x)` first.

Each iteration is a loop that runs once: `continue` goes to the next field. `break` is E0832
(the body is not a loop at run time). Errors found while checking an iteration say which
field or variant it was for (`in the comptime for iteration over field b of P`).

## Choosing code at compile time

`comptime if c { ... } else { ... }` checks only the branch that `c` selects. The condition
is evaluated while the code is checked. It may use literals and constants (integers, `f64`, `bool`, `str`), `f.name`, `f.index`,
`v.name`, `v.index`, attribute values (`attr[A](f).key`), `has_attr[A](f)`, `+ - *`, `!`,
`&&`, `||`, comparisons and `is_enum_type[T]` (whether a type is an enum, not a record; a
[derived trait's](traits.md) default body tells the two apart with it); anything else is E0832. The branch that isn't taken can be code
that wouldn't type-check for this field, which is what lets a codec skip a field whose type
can't be encoded. With the constants `sys.ARCH` and `sys.OS` of `core.sys` the same statement
chooses code by the [target](../tooling/compiler.md#the-target-sysarch-and-sysos).

```eider
attr show { skip: bool = false, name: str = "" }

trait Text { fn text(self) -> String }

impl Text for i64 {
    fn text(self) -> String { String.from_int(self) }
}

impl Text for String {
    fn text(self) -> String { self.copy() }
}

type Job = {
    id: i64,
    @[show(name = "title")] name: String,
    @[show(skip)] lock: Mutex[i64],
}

fn line[T](x: T) -> String {
    let mut out = String.from("")
    comptime for f in fields(T) {
        comptime if !attr[show](f).skip {
            comptime if attr[show](f).name == "" { out.push_str(f.name) } else { out.push_str(attr[show](f).name) }
            out.push_str("=")
            out.append(x.[f].text())
            out.push_str(" ")
        }
    }
    out
}

fn main() uses io {
    print(line(Job(7, String.from("build"), Mutex.new(0))))
}
```

```output
id=7 title=build 
```

`lock` is a `Mutex`, which has no `text`: the skipped branch is never checked for it. A
`continue` inside a `comptime if` would not have helped. The statements after it would
still be checked for every field, so a field that can't be handled needs the rest of the
body in the `else` branch.

## Building values

A record or variant can be built from one value per field: a `comptime for` over its fields
is the argument list, and its body's value is each argument.

```eider
trait Zero { fn zero() -> Self }

impl Zero for i64 {
    fn zero() -> i64 { 0 }
}

impl Zero for bool {
    fn zero() -> bool { false }
}

fn zero_of[F: Zero]() -> F { F.zero() }

fn blank[T]() -> T {
    T(comptime for f in fields(T) { zero_of() })
}

type Flags = { count: i64, on: bool }

fn main() uses io {
    let f: Flags = blank()
    print(f.count)
    print(f.on)
}
```

```output
0
false
```

`T(...)` constructs the record a type parameter stands for; `v(...)` builds variant v. In
the body, `?` may return an error from the enclosing function, and an expression whose type
comes from what is expected (`zero_of()` above, or `decode(inout r)?`) gets the field's type.

## Methods

`comptime for m in methods(X)` goes over methods, in declaration order, so code can be written
once for every method of a service: a table of routes, a dispatcher, a wrapper that logs each
call. What `X` is decides which methods:

| `X` | The methods |
|---|---|
| a trait (`methods(Greeter)`) | the trait's methods that take `self` |
| `dyn Trait`, also through a type parameter | the same, callable on a value of that type |
| any other type | the methods with `self` of the type's own `impl` blocks (not those of its trait impls) |

| Expression | Value |
|---|---|
| `m.name`, `m.index` | the method's name (a `str`) and position |
| `m.params` | how many parameters it has after `self`, a `usize` |
| `m.Result` | its result type (a type: `let r: m.Result = ...`) |
| `fields(m)` | its parameters after `self`: `p.name`, `p.index`, and the type `p.Type` |
| `attr[A](m)`, `has_attr[A](m)` | the attributes written before the method (also on a parameter: `attr[A](p)` gives the defaults) |
| `x.[m](args)` | a call of method m on x, checked like `x.name(args)` |

An attribute goes before a method of a trait or an impl as it goes before a function:
`@[route(path = "/hello")] fn hello(self, ...)`. The attributes of a trait's method are read
from the trait, whatever implements it.

`x.[m](...)` is an ordinary call: the arguments are checked against the method's parameters,
`inout self` needs a mutable `x`, and a method that came from a trait is called through that
trait. The method's signature may name types that are private to the module that declares it: a
library's reflective code reads them through `p.Type`, `m.Result` and the call, as `f.Type`
reads the type of a private record's field. As with a constructor, a `comptime for` over the parameters can be the argument list,
one argument per parameter, each with the parameter's type expected:
`x.[m](comptime for p in fields(m) { decode[p.Type](inout r)? })`.

```eider
attr route { path: str = "" }

trait Greeter {
    @[route(path = "/hello")]
    fn hello(self, name: String) -> String
    @[route(path = "/add")]
    fn add(self, a: i64, b: i64) -> i64
    fn ping(self) -> bool
}

type English = { greeting: str }

impl Greeter for English {
    fn hello(self, name: String) -> String { "{self.greeting}, {name}" }
    fn add(self, a: i64, b: i64) -> i64 { a + b }
    fn ping(self) -> bool { true }
}

trait Arg { fn arg(text: str) -> Self }

impl Arg for String {
    fn arg(text: str) -> String { String.from(text) }
}

impl Arg for i64 {
    fn arg(text: str) -> i64 { text.len() as i64 }
}

fn make[T: Arg](text: str) -> T { T.arg(text) }

/// Calls the method that serves `path`, each argument made from `text`.
fn serve(g: dyn Greeter, path: str, text: str) uses io {
    comptime for m in methods(dyn Greeter) {
        comptime if has_attr[route](m) {
            if path == attr[route](m).path {
                let r: m.Result = g.[m](comptime for p in fields(m) { make[p.Type](text) })
                print("{m.name}/{m.params}: {r}")
            }
        }
    }
}

fn main() uses io {
    let g: dyn Greeter = English("hello")
    serve(g, "/hello", "world")
    serve(g, "/add", "four")
    serve(g, "/ping", "")
}
```

```output
hello/1: hello, world
add/2: 8
```

A function type has a shape too: `fields(F)` goes over the parameters of function type `F`
(`a.index`, `a.Type`), and `F.Result` is its result type.

What reflection over methods does not do: it reads methods, it doesn't declare them. Code can
call every method of a trait, but it can't make a type that implements the trait (a client
stub with one method per trait method); that still takes a [generated
module](comptime.md#generated-modules). Methods without `self` and methods with type
parameters of their own are listed only when they take `self`; a generic method is called with
its type arguments inferred, like any call.

## Cost and limits

Reflection costs what writing the code by hand would: each specialization is checked and
compiled like any other generic instance. It runs no code at compile time; a `comptime`
constant that calls reflective code is evaluated by the interpreter like any other (see
[Compile-time evaluation](comptime.md)). Reflection reads types; it doesn't create them.
`fields(...)` has no tuples. `comptime if` conditions can't call functions, and `break` can't
leave a `comptime for`.

## Errors

| Code | When |
|---|---|
| E0830 | `fields` of a non-record, `variants` of a non-enum, `x.[f]` on a value of another type, a member other than `name`, `index`, `matches` (a method: `params`), a `comptime for` argument list that doesn't go over the fields it builds or the parameters of the method it calls, `x.[m]` of a method without a call, `x.[f](...)` of a field |
| E0831 | a reflected name used as a value, `x.[e]` where e isn't a `comptime for` variable |
| E0832 | a `comptime if` condition that isn't known while checking, `break` in a `comptime for` |

## Reading a specialization

A reflective body is checked once per type it is used for, with the `comptime for` loops
unrolled over that type's fields or variants. `eiderc expand file.ei` prints those
specializations as Eider source, so what a `@[derive]`d method does for `Point` can be read,
not guessed:

```text
// requested by the call at app.ei:24:26
fn Point.enc(self: Point, inout out: String) {
    // iteration of an unrolled `comptime for`
    {
        self.x.enc(inout out)
    }
    // iteration of an unrolled `comptime for`
    {
        self.y.enc(inout out)
    }
}
```

The source is read back from the typed IR the backends compile: temporaries are folded into
the expressions that use them, fields are named, and the operations the source never spells
(clones, drops, bounds-check markers) are left out, so it is for reading, not for compiling
again. `eiderc expand --ir file.ei` prints the IR itself (the text `eiderc ir` prints for
those functions). `eiderc expand file.ei Point.enc` prints the functions with that text in
their name. The comment above a specialization names the call that asked for it; when that call
is itself inside another specialization, the chain follows (`requested by the call at
app.ei:8:22 (in `Pair.enc`), requested by the call at app.ei:24:26`). The language server
answers the same question through the custom request `eider/expand` (the specializations for
the symbol at a position, as source), and a call of a derived method already goes to the
trait's reflective body. When the body fails to check for one type, the error names the
iteration (`field y of Point`), the specialization (`while specializing Point.enc`) and the
call that asked for it (`requested by the call at app.ei:15:5`).

