# Generators

A generator is a function that gives a sequence of values one at a time: its body runs until
a `yield`, hands that value to whoever asked, and goes on from there when the next value is
asked for. It is the direct way to write a lazy sequence whose logic is a loop with state:
the lines of a text, the nodes of a walk, the chunks of a list.

```text
gen_item = ["pub"] "gen" "fn" name [generics] "(" [params] ")" "->" type ["uses" cap {"," cap}] block
stmt     = ... | "yield" expr
```

```eider
gen fn count(from: i64, to: i64) -> i64 {
    let mut i = from.copy()
    while i < to {
        yield i
        i += 1
    }
}

gen fn words(text: String) -> String {
    let mut cur = String.from("")
    for i in 0..text.len() {
        let b = text.byte(i)
        if b == 32 {
            if cur.len() > 0 {
                yield cur
                cur = String.from("")
            }
        } else {
            cur.push_byte(b)
        }
    }
    if cur.len() > 0 { yield cur }
}

fn main() uses io {
    for n in count(1, 4) { print(n) }
    for w in words(String.from("lazy  by default")) { print(w) }
    print(count(0, 1000000).filter(|n| n % 7 == 0).map(|n| n * n).take(3).collect())
}
```

```output
1
2
3
lazy
by
default
[0, 49, 196]
```

The type after `->` is the type of each yielded value. Calling the function runs none of its
body: it returns the generator, a value that holds the arguments. Each request for a value
runs the body up to the next `yield`; when the body ends, or at a `return`, the sequence is
over, and asking again gives `None` again. The last line above builds a million-item sequence
and runs only as much of it as `take(3)` needs.

`gen` and `yield` are words only here: `gen` before `fn` at the start of an item, `yield` at
the start of a statement in a generator's body. Elsewhere they are ordinary names.

## Using a generator

- **`for x in g`.** A `for` loop takes a generator directly.
- **As a `std/iter` sequence.** A generator implements `iter.Seq` (see `std/iter`), so it has
  `next`, the adapters (`map`, `filter`, `take`, `zip`, ...) and the consumers (`collect`,
  `fold`, `count`, ...), and it can be passed where `S: iter.Seq` is expected. No import is
  needed to call them. A `for` loop takes any `Seq`, a generator or not.
- **By hand.** `g.next()` on a `let mut g` gives `Some(value)`, then `None` for good.

A generator that names capabilities (`gen fn lines(path: String) -> String uses fs`) uses
them when it is asked for a value, not when it is made. `Seq`'s `next` can't use capabilities,
so such a generator is not a `Seq`: it implements the language's `Iter`, which a `for` loop
takes, and the loop's function needs the capabilities.

```eider
gen fn countdown(n: i64) -> i64 uses io {
    let mut i = n.copy()
    while i > 0 {
        print("about to give {i}")
        yield i
        i -= 1
    }
}

fn main() uses io {
    for n in countdown(2) { print(n) }
}
```

```output
about to give 2
2
about to give 1
1
```

## What a generator is

The compiler turns the body into a state machine. The generator is a record: a state number
and one field for every variable (or value in the middle of an expression) that is still
needed after some `yield`. A `yield` stores those and returns the value; the next call loads
them and jumps back in. So:

- **No allocation and no thread.** A generator is a plain value on the stack, of a size known
  when the program is compiled. It works the same in `--wasm` builds and at compile time
  (a `comptime` constant can run one).
- **It is a value.** The arguments are copied into it when it is made. `g.copy()` is an
  independent generator that goes on from where `g` is; passing it or storing it follows the
  ordinary rules. Dropping a generator that has not finished drops what it holds.
- **Its type has no name.** Write `let g = count(0, 3)` and let the type be inferred, or take
  one as a type parameter (`fn total[S: iter.Seq](s: S)`). A generator can be generic
  (`gen fn chunks[T](xs: List[T], n: usize) -> List[T]`).

## Limits

| Not allowed | Why, and what to write |
|---|---|
| `inout` parameters, `self`, default arguments | the body runs after the call has returned; a generator is a function, not a method: pass the value as a parameter |
| `return value` (E0834) | `return` only ends the sequence |
| `yield` in a closure inside the body (E0834) | a closure is another function; use a loop |
| `defer` (E0834) | the generator may be dropped between two `yield`s, before the deferred code ran; hold the resource in a type with its own `Drop` |
| `?` | the body returns nothing to carry the error; yield a `Result` and stop: `yield Err(e)` then `return` |
| a generator running itself inside itself (E0108) | its state would contain itself; collect the inner sequence first, or keep an explicit stack |
| a `yield` in the middle of an expression that already holds a value (E0834) | bind the earlier parts with `let`, or give the `yield` a statement of its own |

A reference into one of the generator's own variables (`let x = xs[i]`) may be alive across
a `yield`: it is the place, read again when used.

## Cost

Asking for a value is a function call; the stored variables are written at a `yield` and read
back at the next call, and code before the resumed `yield` is skipped by a few tests of the
state. A loop over a generator costs about what the same loop written with an explicit state
record costs, and the adapters of `std/iter` wrap it without allocating.
