# Lexical structure

The lexer turns a source file into tokens: identifiers, keywords, integer literals, string
literals, operators and punctuation, and newlines. This page defines each of them. The
grammar built on the tokens is in [Grammar](grammar.md).

## Source files

A source file has the extension `.ei` and is UTF-8 text. Outside string literals and
comments, only ASCII is allowed; any other character is E0001 "unexpected character".
Spaces, tabs and carriage returns separate tokens and are otherwise ignored. Diagnostics
give positions as line and column, where columns count Unicode scalar values, not bytes.

## Newlines

A newline is a token: it ends a statement, as `;` does. A run of blank lines is one
newline. The parser skips newlines where a statement can't end:

- after a binary operator (`a +` newline `b`), after `=` in `let` and in assignments, after
  `=>` in a match arm, and after `->` and `uses` clauses that start on the next line;
- inside `( )` and `[ ]`: between call arguments, parameters, tuple and array elements,
  type arguments and the elements of a type;
- before `{` of a function body, before `else`, and around match arms;
- before a line that starts with `.`, which continues the expression of the line before it
  (a method chain; comment-only and blank lines may come between);
- before a line that starts with one of the binary operators `&&`, `==`, `!=`, `<=`, `>=`, `+`,
  `/`, `%`, `^`, `<<`, `>>`, `+%`, `-%` and `*%`: no expression can begin with one, so the line
  continues the expression above it.

A line that starts with any other operator doesn't continue the line above. `-x` on its own line is a
negation, and `|| b` is a closure without parameters: where nothing takes its value it is E0124, whose
help says to put the operator at the end of the line above. `*`, `<`, `>`, `&` and `|` at the start of a line
are errors with the same help. These operators go at the end of the line.

```eider
fn main() uses io {
    let total = 1 +
        2 +
        3
    let small = total < 10
        && total != 5
    let text = String.from("eider")
        .slice(0, 3)
        // a comment between the lines of a chain
        .len()
    print(total)
    print("{small}")
    print(text)
}
```

```output
6
true
3
```

## Comments

- `//` starts a line comment, to the end of the line.
- `/* ... */` is a block comment. Block comments don't nest: the first `*/` ends it. An
  unterminated block comment is E0001.
- `///` is a line comment to the compiler. By convention a `///` comment before an item is
  its documentation, read by eider-doc; its first sentence is the item's summary, and code
  blocks in it are tests (`docs/site/CONTRACT.md`).

```eider
/// The answer, computed slowly.
fn answer() -> i32 {
    /* six times
       seven */
    6 * 7 // the product
}

fn main() uses io {
    print(answer())
}
```

```output
42
```

## Identifiers

An identifier starts with an ASCII letter or `_` and continues with ASCII letters, digits
and `_`: `count`, `_tmp`, `Point3`, `max_len`. Identifiers are case-sensitive. Types,
functions, variables, fields, variants, modules and labels are all identifiers, and so are
the segments of a module path (`import std.encoding`): a module whose file name is a keyword
or not an identifier (`comptime.ei`, `my-mod.ei`) has no dotted path.

`_` alone is not a name: in a pattern or a `let` it discards the value (`let _ = f()`), and
it can't be read.

## Keywords

These 30 words are reserved and can't be used as names (E0001 "`fn` is a keyword and can't
be used as a name"):

```text
as        assert    break     comptime  const     continue  else      export
extern    false     fn        for       if        impl      import    in
inout     let       match     module    null      pub       return    test
trait     true      type      unsafe    uses      while
```

`var`, the 0.6 spelling of a mutable variable that copies, is not reserved any more: a
statement that starts with `var` and a name is E0001 with a help that shows `let mut`.

`null` is reserved so that it can't mean anything: using it is E0402 ("absence is modelled
with Option[T]").

Some words have a meaning only in one position and are ordinary identifiers elsewhere:

| Word | Meaning |
|---|---|
| `mut` | before a name in `let mut x` and in a pattern `mut x` (`let mut = 1` declares a variable named `mut`) |
| `self` | the receiver parameter of a method, written without a type |
| `Self` | in a trait or impl, the type being implemented |
| `_` | the wildcard pattern |
| capability names | `io`, `fs`, `net`, `clock`, `threads`, `ffi`, ... after `uses` (see [Capabilities](capabilities.md)) |
| type names | `i32`, `String`, `List`, `Option`, ... are names, not keywords |
| `from` | an ordinary name; after an import path it is E0001 ("`from` imports are not supported") |
| `std`, `core` | ordinary names, but `import std` and `import core` import the toolchain's package namespaces |

## Integer literals

```text
int_literal = digit {digit | "_"}
            | ("0x" | "0X") hex_digit_or_underscore {hex_digit_or_underscore}
```

- Decimal: `0`, `42`, `1_000_000`. `_` may appear anywhere after the first digit and is
  ignored.
- Hexadecimal: `0xff`, `0XAB`, `0x_dead_beef`; the digits are case-insensitive. `0x` with
  no digits is E0001 "expected hex digits after 0x".
- There are no octal or binary literals, no type suffixes (`5u8` is the literal `5`
  followed by the name `u8`, a syntax error). Float literals are separate (below).
- A literal is non-negative; `-5` is the negation operator applied to `5` (folded to a
  constant; see [Expressions](expressions.md)).
- A literal larger than the largest `i128` value is E0001 "integer literal too large". Any
  smaller literal lexes, and the checker then requires it to fit its type (E0501, see
  [Types](types.md#integer-literals)).

## Float literals

A decimal literal is a float when it has a fraction (`1.5`: a `.` followed by a digit), an
exponent (`1e-3`, `2E10`, `1e+5`) or a suffix (`2.5f32`, `7f64`); `_` may separate digits
after the first. `1.` is the integer `1` followed by a dot (`3.max(4)`, `0..5`), and after a `.`
(`t.0.1`) the lexer takes only an integer. The text is read exactly (the nearest float, ties
to even). Without a suffix the literal has the expected type if it is a float, else `f64`; a
literal that doesn't fit its type is E0501 and a malformed exponent (`1.5e+`) E0001. There are
no hexadecimal floats, and no `inf` or `nan` literals ([`std/math`](../../std.md) has them).

## String literals

A string literal is text between double quotes, on one line. It has type `str`. A `{` or `}` in it is
[interpolation](#interpolation); raw and multi-line literals are below. Any UTF-8
text may appear in it except a newline, an unescaped `"` and an unescaped `\`; a literal
not closed on its line is E0001 "unterminated string literal".

| Escape | Means |
|---|---|
| `\n` | newline (10) |
| `\t` | tab (9) |
| `\r` | carriage return (13) |
| `\"` | `"` |
| `\\` | `\` |
| `\xNN` | the ASCII character NN: exactly two hex digits, either case, `01` to `7f` |
| `\u{H}` | the Unicode scalar value H, one to six hex digits, encoded as UTF-8 |

Refused escapes are E0001 at the backslash, with a message saying why:

- `\0`, `\x00`, `\u{0}`: a string can't contain NUL. A `str` is a NUL-terminated C string,
  and a `String` is UTF-8 text without NUL; bytes that include 0 belong in a `List[u8]`
  (a [byte string](#byte-strings), `b"a\0b"`, is one).
- `\x80` to `\xff`: a lone byte above 7f isn't valid UTF-8; write the character as
  `\u{...}`.
- `\x` with fewer than two hex digits; `\u` without braces, or with no or more than six
  digits; a surrogate (`\u{d800}` to `\u{dfff}`); a value above `\u{10ffff}`.
- any other character after `\` ("unknown escape sequence").

**Adjacent literals** separated only by spaces on one line are one literal:
`"GET / HTTP/1.1\r\n" "Host: x\r\n"` is a single token. Literals on different lines are
not joined.

There are no character literals (`'a'` is E0001). Literals that span lines are
[multi-line strings](#multi-line-strings); std ([fmt](api:std/fmt)) has the formatting of
[interpolation](#interpolation) as functions.

```eider
fn main() uses io {
    let s = "tab\there, quote \" and backslash \\"
    print(s)
    print("\x41\u{e9}\u{1F600}")
    print("one " "literal")
    print("\u{e9}".len())
}
```

```output
tab	here, quote " and backslash \
Aé😀
one literal
2
```

```eider,compile_fail=E0001
fn main() uses io {
    print("nul \0 inside")
}
```

### Raw strings

`r"..."` is the text exactly as written: a backslash is a backslash, there are no escapes,
and it never interpolates, so it is the form for text full of braces (JSON, CSS). To put
`"` in one, add the same number of `#` on both sides: `r#"say "hi""#`. A raw string is on one
line, has type `str`, and joins adjacent literals like any other. `r"""` starts a raw
[multi-line string](#multi-line-strings): the same rules for its lines and indentation,
with no escapes and no interpolation.

```eider
fn main() uses io {
    print(r"C:\temp\new")
    print(r#"{"key": "value"}"#)
    print(r"\d+" "\n" r"done")
}
```

```output
C:\temp\new
{"key": "value"}
\d+
done
```

### Byte strings

`b"..."` is a byte string: a literal of type `List[u8]`, for the bytes of a binary format rather
than text. Every byte can be written in it:

| Escape | Means |
|---|---|
| `\0` | the byte 0 |
| `\xNN` | the byte NN: exactly two hex digits, `00` to `ff` |
| `\n` `\t` `\r` `\"` `\\` | as in a string |
| `\u{H}` | the UTF-8 bytes of the Unicode scalar value H |

Any other character is its UTF-8 bytes. Nothing interpolates: `{` and `}` are bytes. A byte
string is on one line (E0001 "unterminated byte string literal" otherwise), it does not join
a literal next to it, and each time it is evaluated it gives a new list. `b` alone is still an
ordinary name: only `b` directly followed by `"` starts a byte string. Strings keep their
rule: a `str` or `String` never holds NUL.

```eider
fn main() uses io {
    // a device tree's `compatible`: two strings, each ended by NUL
    let compat = b"arm,pl061\0arm,primecell\0"
    print(compat.len())
    print(b"\x00\xff{}")
}
```

```output
24
[0, 255, 123, 125]
```

### Multi-line strings

`"""` at the end of a line starts a multi-line string, and a line holding only `"""`
(after spaces or tabs) ends it. The indentation in front of the closing `"""` is removed
from every line of text, so the literal can be indented with the code around it. The text
starts after the opening line break and ends before the last one. Escapes work as in a
one-line literal, `"` needs no escape, and a `\` at the end of a line joins the next line
to it (no line break). A line of text indented less than the closing `"""` is E0001, except
an empty or blank line. The closing `"""` may be followed by more code (`""".len()`).

```eider
fn main() uses io {
    let query = """
        SELECT name
          FROM users
         WHERE id = 1 \
        LIMIT 1
        """
    print(query)
}
```

```output
SELECT name
  FROM users
 WHERE id = 1 LIMIT 1
```

A multi-line string interpolates like any other. `"""` followed by more text on its line is
not one: `"""x"""` is `""`, `"x"` and `""` joined, which is `"x"`.

### Interpolation

A string literal with a `{expr}` in it builds a `String` from text and values: each `{expr}`
is replaced by the value's text through [Show](traits.md#show), the same text `print`
writes. A literal with none is a `str`, whatever else is in it. `{{` and `}}` stand for `{`
and `}` in every plain literal, and a lone `{` or `}` that is no `{expr}` is E0001; a
[raw string](#raw-strings) never interpolates. The expressions are evaluated left to right.
An expression in braces can be any expression without `{`, `"` or a comment in it (bind such
a value to a name first), on one line.

After the expression, `:` starts a **format spec**:
`[[fill]align][+][#][0][width][.N][x|X|b|o]`.

| Spec | Means |
|---|---|
| `8` | at least 8 characters (Unicode scalar values) wide; numbers align right, everything else left |
| `<8` `>8` `^8` | align left, right or centered in 8 characters |
| `*^8` | the same, filled with `*` (any ASCII character) instead of spaces |
| `+` | a `+` before non-negative numbers (integers and floats) |
| `x` `X` `b` `o` | an integer in hex (lower or upper case), binary or octal |
| `#` | the radix prefix: `0x`, `0X`, `0b`, `0o` |
| `08` | zero padding between the sign or prefix and the digits, to the width |
| `.2` | floats: two places after the point, the exact value rounded half to even |

`+`, `#`, `0` and the radix letters apply only to integers (E0412 otherwise); a width, fill
and alignment apply to any type with Show. A float also takes a precision, `.N` (`{x:.2}`; `N` up to 400): the exact value rounded
half to even to N places, alongside the width, fill, alignment, `+` and `0` (`{x:+08.2}`); `x`, `X`, `b`, `o`
and `#` are for integers, and a precision on an integer is E0412. A spec that doesn't have this shape is E0001 at the character that is wrong.

```eider
type Item = { name: str, count: u32 }

fn main() uses io {
    let it = Item("bolts", 12)
    let total: i64 = -255
    print("{it.name} x{it.count}")
    print("[{it.name:>8}] [{it.name:<8}] [{it.name:*^9}]")
    print("[{it.count:4}] [{it.count:04}] [{it.count:+}] [{255:#x}] [{total:#06X}] [{5:b}]")
    print("{it} {{braces}}")
}
```

```output
bolts x12
[   bolts] [bolts   ] [**bolts**]
[  12] [0012] [+12] [0xff] [-0X0FF] [101]
Item { name: "bolts", count: 12 } {braces}
```

```eider,compile_fail=E0412
fn main() uses io {
    let word = "text"
    print("{word:x}")
}
```

## Operators and punctuation

Tokens are read longest first (`<<=` before `<<` before `<`).

| Token | Use |
|---|---|
| `+` `-` `*` `/` `%` | arithmetic (checked) |
| `+%` `-%` `*%` | wrapping arithmetic |
| `&` `\|` `^` `~` `<<` `>>` | bitwise operators; `\|` also separates or-patterns and delimits closure parameters |
| `==` `!=` `<` `<=` `>` `>=` | comparison |
| `&&` `\|\|` `!` | logical operators; `\|\|` also starts a closure with no parameters |
| `=` | binding and assignment |
| `+=` `-=` `*=` `/=` `%=` `&=` `\|=` `^=` `<<=` `>>=` | compound assignment |
| `->` | result type |
| `=>` | match arm |
| `..` | range, in `for` only |
| `?` | error propagation |
| `.` | field, method, tuple element, qualified name; `.[` starts a reflected field (`x.[f]`) |
| `@` | an [attribute](attributes.md) |
| `,` `:` `;` | separators; `:` before a type and after a loop label |
| `(` `)` `[` `]` `{` `}` | grouping, tuples, calls; indexing, arrays, type arguments; blocks, records |

Operator precedence is given in [Expressions](expressions.md#operator-precedence). Other
ASCII characters (`#`, `$`, `'`, the backquote) are not tokens and are E0001
"unexpected character".
