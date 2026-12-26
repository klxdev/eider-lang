# Changelog

Eider's versions: the language, the compiler (eiderc), core, std, eider-pkg and eider-doc
share `VERSION`. eider-analyzer, tree-sitter-eider and eider-profiler have the same
MAJOR.MINOR and their own PATCH, and are released together with it. Before 1.0 a MINOR
may break compatibility. The release process: docs/site/tooling/releases.md.

## 0.10.9

### Runtime

- **A thread can wait when no file descriptor is left (#302; decision C993).** The first wait of a `task.spawn_thread`
  thread made an `eventfd`; with none to be had the program ended with "wait on a closed parker". A thread that only
  waits to be woken (`Parker.park`, and channels, locks and tokens on such a thread) no longer uses a descriptor. A
  wait for a descriptor and a parker together still does, and is an `Err` with the system's reason. Test:
  `tests/core/task_test.c` (`test_few_descriptors`, with 0 to 16 descriptors left).
- **The scheduler gives back what it opened when it can't start (#303; decision C993).** Under a low `ulimit -n` the
  first `spawn` took every descriptor there was and fell back to threads without closing them, so the program could
  open nothing from then on. It now runs with fewer reactors when descriptors are short, always leaves at least four
  free, and closes its own when it falls back.
- **`signal.watch` works again after descriptors were short for a moment (#303).** The signal pipe's first failure was
  kept for the rest of the program's life.

### Messages

- **"cannot create a thread" says why (#304; decision C994):** `cannot create a thread: Resource temporarily
  unavailable (main.ei)`. A trap that the runtime itself raises has no line, and no longer names a line 0:
  `(main.ei)`, not `(main.ei:0)`. A test that compares such a message in full needs the new text.
- **A help for the most common first mistakes (#305; decision C995).** Text where bytes or a `String` are wanted and the
  other way round, `+` on text, a value where an `Option` or a `Result` is wanted and the other way round, methods
  under the name another language gives them (`map.set`, `list.append`: with a fix) or that are functions of
  `std.strings` and `std.sort`, a misspelled method, methods of an array, and records written `P { x: 1 }` or
  `P(x: 1)`. No program is newly accepted or rejected. Tests: `compiler/tests/check/multi/first_mistakes.ei`,
  `record_literals.ei`, and `tests/run/first_mistakes.ei`, which runs what the helps say to write.

### Tests

- **A test run repeats only what a change can affect, and runs in parallel (decision C992).** `scripts/verify.sh`,
  `qualify.sh`, `clang-matrix.sh`, `check-tools.sh` and `selfhost.sh` in a release reuse what passed on the same inputs
  (`scripts/green.sh`; `VERIFY_ALL=1` runs everything), and `test-compiler.sh`, `check-tools.sh` and `tests/run.sh`
  run their parts side by side. See docs/site/tooling/releases.md, "What a test run repeats".

## 0.10.8

### Soundness

- **Every copy of a `std.fd.Owned` is the same descriptor (#300; decision C989).** `.copy()`, or a write to one that
  something else still held, made a second owner of the same number: the first to go closed the descriptor
  under the other, and the second closed whatever file or socket had the number by then. The copies now
  share one owner, as those of an `Atomic` do, and the descriptor is closed when the last goes. The same
  holds for `fs.Lock`, where a copy that went released the lock. Both records have a new field, so code that builds one
  itself, not with `fd.own` or `fs.lock`, no longer compiles. Test: `tests/std/fd_copies.ei`.

### Language

- **A line that starts with `-` and is dropped is an error (#299; decision C990).** `let x = a` followed by `- b` lost
  the `- b`: the line is a negation, a statement of its own. It is now E0124, as a dropped closure is, with the help
  "to continue the line above, put `-` at its end". This also covers `- b * 2` and longer lines.

  - **Newly rejected.** Only a line that starts with `-`, comes after a line that ends like an operand, and
    whose value nothing takes. A last line `-b` that is a block's value, and an arm `-1 => ...`, are as before.

### Tools

- **`eider-pkg`: runs that share a store no longer break each other (#301; decision C991).** Two fetches at the same
  time used one staging directory and emptied it under each other ("cannot read ...", "has no tag ..."). Each run
  now has its own, finished packages are renamed into place, and one run at a time updates a mirror. A clone
  that was interrupted no longer leaves a broken mirror behind, and what killed runs leave in `$EIDER_HOME/tmp` is removed
  after a day. This needs 0.10.8 or later in every run: an older `eider-pkg` that uses the same store at the
  same time can still disturb the others.

## 0.10.7

### Soundness

- **A value with a `Drop` that is sent to another thread is dropped once (#296; decision C983).** A record
  with its own `Drop` that was still held where it crossed (`Chan.send`, `sync.lock`, a capture of
  `spawn`, a closure that was itself sent, `Mutex.new`/`set`/`get`, `Task.join`; also inside other values)
  got a second owner, and `drop` ran for both. A `std.fd.Owned` put in a `sync.Lock` was closed as soon
  as the variable it came from went out of scope, and its number could by then be another file or
  socket. The holders on all threads now hold one value, and `drop` runs when the last of them goes.
  A crossing also no longer calls the type's own `Copy`. No source changes are needed; a
  program that counted on one `drop` per thread sees fewer. Test:
  `tests/safety/run/s11_a_value_with_drop_has_one_owner.ei`.

### Language

- **Constants on types (#295; decision C987).** A `const` in an `impl` block belongs to the type and is read through
  its name, also from other modules, in other constants, in `comptime` and as a pattern:

  ```
  type Span = distinct i64
  impl Span {
      pub const ZERO: Span = 0
      pub const SECOND: Self = 1000
  }
  match span { Span.ZERO => "none", _ => "some" }
  ```

  It is private to its module without `pub`. A name the type already has (a variant, a method, a
  constant) is E0107. Not yet in generic impls and trait impls (E0001).
- **The limits of the numeric types have names (#292; decision C988).** `MIN`, `MAX` and `BITS` on every
  integer type, and `MIN`, `MAX`, `MIN_POSITIVE`, `EPSILON`, `INFINITY`, `NEG_INFINITY` and `NAN` on `f32` and
  `f64`: `const NO_LIMIT: u32 = u32.MAX`. The integers' limits work as patterns and count as the literal
  they are; `BITS` has the type itself, as a shift count does. `std/math`'s names stay. A variable,
  constant or import named `u32` keeps its meaning.

  One reading changes. In a pattern the compiler ignored what stood before the last dot, so `u32.MAX` was
  the module's own constant `MAX`, or without one a new variable that matched everything. It is now the limit, and
  another name after a numeric type (`u32.max`) is E0110.

### Compiler

- **A `Map` whose keys come and go no longer grows without end (#298).** Removing an entry leaves a
  mark in its slot, and an insert that found the table full of entries and marks always doubled
  it. A map with a handful of live entries and ever new keys (requests by id, for example) took more
  memory for as long as the program ran: 148 MB after 16 million keys, of which 16 were live. The table is now
  rebuilt at the same size when the live entries fill at most half of it; the same program stays
  below 1 MB and takes a quarter of the time. The order of such a map's keys can differ from
  0.10.6's, also with `Map.deterministic()`; it is still the same on every run and in comptime
  evaluation. Tests: `compiler/tests/run/maps_reuse.ei`, `tests/run/comptime_builtins.ei`.
- **`Map` lookups with a `List[u8]` key are as fast as with text (#290; decision C984).** A byte list was
  hashed and compared one byte at a time; it is now hashed in one go, as a `String` is, and `==` of
  any two Lists of integers compares their memory. With 5,000 keys a `get` went from 212 to 293 ns to
  34 to 41 ns for keys of 4 to 7 bytes, and from 1,265 to 1,490 ns to 42 to 47 ns for paths of some 40 bytes. The
  order of a `Map.deterministic()` and the value of `x.hash()` are unchanged, so lookups in a deterministic
  Map hash as before. Test: `compiler/tests/run/map_bytes_keys.ei`.
- **An expression goes on in a line that starts with a binary operator, and a closure that is dropped is
  an error (#297; decision C985).** A line starting with `&&`, `==`, `!=`, `<=`, `>=`, `+`, `/`, `%`, `^`, `<<`,
  `>>`, `+%`, `-%` or `*%` continues the expression above it; it was always E0001 before.
  `||` can't be one of them, because `|| b` is a closure: `let x = a` followed by `|| b` compiled and lost
  `b`, with a wrong result, or with a right one and a copy of everything the closure captured.

  - **Newly rejected (E0124).** A closure literal whose value nothing takes: a statement, or the last
    line of a loop body, a function without a result, or a block, branch or arm whose value is
    dropped. It did nothing. To rewrite: put the `||` at the end of the line above; `let _ = || b`
    keeps a closure that is really meant to be dropped.

  A closure that is a block's used value is accepted as before. If the value should have another type,
  the type error now has the same help, as do `*`, `<`, `>`, `&` and `|` at the start of a line. `eiderc fmt`
  indents the new layout. Tests: `compiler/tests/run/line_operators.ei`,
  `compiler/tests/check/fail/e0124_*.ei`.

- **A generic type or function that needs ever larger instances of itself is E0123 (#294; decision C986).**
  `type P[T] = { v: T, next: Box[P[List[T]]] }` ended the compiler with "stack overflow", and a function
  calling itself with `List[T]` made it run until memory was full. The error names the
  declaration and its first two instances. Tests: `compiler/tests/check/fail/e0123_*.ei`,
  `compiler/tests/check/pass/generic_nesting_finite.ei`.

### Licence

- Eider is licensed under the Apache License, Version 2.0. `LICENSE` is in the repository, the source bundle and
  each toolchain archive.

## 0.10.6

### Soundness

- **A reference is in use until the access through it is made (#279; docs/design/soundness-policy.md, S0; decision C978).**
  The checker counted a reference or a mutable alias as used where its name stands. The access
  through it is made later, after the other operands of the same expression have run: the
  index, the value assigned, a later argument. When that expression was the reference's last
  use, an operand that wrote the variable the reference points into was not rejected, and the
  pointer was not set again. Accepted programs without `unsafe` crashed, read freed memory, or
  wrote into a value that a copy shared. Present in every release with references that was
  tried (0.10.2 to 0.10.5).

  ```
  let mut xs = List[Item(String.from("first"), List[1, 2, 3]), Item(String.from("second"), List[4, 5, 6])]
  let o = xs[1].tags
  print(o[wreck(inout xs)])        // 0.10.5: accepted, reads freed memory
                                   // 0.10.6: error[E0308]: can't pass `xs` as `inout` while `o` refers into it
  ```

  A reference is now in use up to the statement that reads or writes through it, so the
  protection rule applies to the operands in between as it applies between two statements:

  - **Newly rejected (E0308).** An access through a reference or alias, as its last use, with
    an operand that frees, moves or replaces what it refers to, or that changes what a
    read-only reference names. With `a` a mutable alias (`let mut a = xs[i]`, a `mut` pattern
    binding) and `f` an operand that writes the variable (`f(inout xs)`, `xs.pop()`, a method
    of it with `inout self`): `a = f()`, `a.name = f()`, `a[i] = f()`, `a[f()] = v`,
    `a[i] += f()`, `a.n = a.n + f()`, `a.replace(f())`, `a[f()].take()`, `a.push(f())`,
    `a.insert(i, f())`, `a.swap(i, f())` and the other builtins that change `a`,
    `a.field.push(f())`, `g(inout a, f())`, `a.method(f())` with `inout self`. With `o` a
    read-only reference or pattern binding: `o[f()]` and `o.field[f()]` wherever the element
    is read (an operator, a cast, an interpolated string, a `match` scrutinee, the
    initialiser of a `let`), and `let q = o[f()]`. These were rejected already when the
    reference had one more use after the statement; now the access itself counts.

    To rewrite: evaluate the operand before the reference is bound, or bind a copy (the fix the
    error offers: `.copy()` at the binding; writes through a copy change only the copy).

    ```
    let o = xs[1].tags                 let k = wreck(inout xs)
    print(o[wreck(inout xs)])    =>    let o = xs[1].tags
                                       print(o[k])

    let mut a = xs[1]                  let v = next(inout xs)
    a.n = next(inout xs)         =>    let mut a = xs[1]
                                       a.n = v
    ```

  - **Fixed without an error.** An operand that copies the variable while a mutable alias into
    it is about to be written (`a.push(stash(xs, inout saved))`, `f(inout a, same(xs))`): the
    alias's path is made its own again after the operand, so the copy keeps its value and a
    callee that gets the alias `inout` and the copy by value sees two values. An operand that
    writes a place the reference does not overlap (another field of the element) and thereby
    moves the buffer: the pointer is set again after it.
  - **Unchanged.** A reference that is read as an operand (an ordinary argument, a read-only
    receiver, an operand of `==`, an element of a tuple or List literal, a part of an
    interpolated string, the receiver of `len`, `byte`, `slice`, `contains`, `get`) is read
    where its name stands, as a snapshot when a later operand can write the variable. These
    programs are accepted and print what they printed.

  Three of the newly rejected shapes did not corrupt memory in 0.10.5: a read-only reference
  into a record without `Drop` (`let o = p.items`) indexed by an operand that writes `p` (the
  read-only name showed the value after the write), the accesses above inside a generator
  (they trapped, or reached the element now there), and `let q = o[f()]` (bounds-checked
  again). They are errors for the same reason as the others. Nothing in the compiler, the
  standard library, packages/, the tests or the sibling libraries is newly rejected, and the
  compiler's own IR is unchanged. Tests: `tests/checks/fail/e0308_operand_*.ei`,
  `tests/safety/run/s9_alias_unique_again_after_an_operand_shares.ei`,
  `s9_reference_set_again_after_an_operand_moves.ei`,
  `s9_reference_read_before_an_operand_writes.ei`, `tests/safety/diff/gen5.ei`.
  docs/compiler.md, "C8.121".

### Compiler

- **A sanitizer build instruments your program's own code (#280).** `eiderc build|run|test
  --sanitize[=address|thread]`, `--race` and `EIDER_CFLAGS=-fsanitize=...` passed the flag to
  clang, but clang instruments a function of LLVM IR only when the function carries the
  sanitizer's attribute, and the compiler emitted none. So AddressSanitizer and ThreadSanitizer
  checked the C runtime, the libc calls they intercept and what the allocator sees by itself (a
  double free, a leak), and none of the loads and stores of the code compiled from Eider: a use
  after free or a data race there went unreported. Every function the compiler emits now
  carries `sanitize_address`, `sanitize_thread`, `sanitize_memory` or `sanitize_hwaddress`
  when `EIDER_CFLAGS` (where `--sanitize` and `--race` put their flags) asks for that
  sanitizer, so a sanitizer build checks the whole program. A build without a sanitizer is
  byte for byte what it was. Sanitizer builds of Eider programs are slower and larger than
  before, as instrumented code is (the compiler built with `--sanitize=address`: 4 times the
  run time and 3.4 times the size of the plain build, where 0.10.5's was 1.6 and 2), and a
  deep recursion can now overflow the 8 MiB stack `main` has in a sanitizer build
  (`EIDER_MAIN_STACK` raises it).
  `--sanitize=undefined` is unchanged and now documented for what it is: UBSan's checks are
  inserted by clang's C front end, so they cover the C runtime and C libraries; for Eider code
  the language's own traps (overflow, conversion, division, shift, index) are those checks.
  **What this means for earlier releases:** the sanitizer results quoted for 0.2.0 to 0.10.5
  (run tests, the safety suite, the fuzzing of accepted programs, std and the libraries) are
  evidence about the C runtime and the allocator, not about generated code;
  docs/design/memory-safety.md, "Sanitizers", states exactly what they did and did not cover.
  The first fully instrumented runs (the run tests, `tests/safety`, `tests/std`, 320 generated
  programs of `tests/safety/diff`, 166 accepted mutants of the fuzzer, and the compiler built
  with each sanitizer compiling itself) report no bad access and no race in generated code or
  the runtime, other than the known #279, of whose five reproducers AddressSanitizer now
  reports the three that use freed memory. ThreadSanitizer ran only programs without a
  contained trap (the test machine's TSan cannot follow `longjmp`), and the full-size fuzzing
  and the libraries' sanitizer legs are still to be repeated. Tests: `tests/safety/san` (a
  use after free, a store out of bounds and a data race made by generated code must be
  reported; a correct program must stay clean). See docs/site/tooling/compiler.md,
  "Debugging".

- **`std.math` works in static builds (#284).** In a program built with `--target
  x86_64-linux-musl` or `aarch64-linux-musl` every function of libm (`floor`, `sqrt`, `exp`,
  `sin`, `pow` and the rest) returned NaN, silently; converting such a result to an integer
  then trapped. The C core refers to libm weakly, so that a program without it links, and a
  static link takes no library member for a weak reference. The core of a static build
  (`--target`, or `-static` in `EIDER_CFLAGS`) is now compiled with `-DEC_STATIC_LIBM`, which
  makes the references ordinary ones. If you link an `--object` build statically by hand, add
  that flag to the compile of `eider_core.c` (docs/site/tooling/cross.md). Rebuild static
  programs that use `std.math`. Test: `tests/cross/math.ei`.

- **A type that contains itself is E0108 also when the program uses it (#285).** `type N = { v:
  i64, next: Option[N] }` was reported when it was only declared; a program that also built one
  (`N(1, None)`), compared it or matched on it ended the compiler with "stack overflow". The
  same for cycles through several types, enums, tuples and `pub` types. After the error the
  field that closes the cycle has the error type, so the rest of the program is checked and
  its other errors are reported.

- **A comptime constant that reads an attribute naming a later comptime constant (#283).**
  `const LEVEL: i64 = comptime level()`, where `level` reads by reflection an attribute value
  that names `K`, a comptime constant not evaluated yet, was dropped without a message:
  `check` said ok, and `build` and `run` stopped with "internal error: the LLVM backend can't
  lower main: an aggregate constant", or, when the constant was only formatted into text,
  printed nothing for it. `LEVEL` now waits for `K`, as was intended, and a cycle is reported.
  The compiler's tests now lower every program `check` accepts in compiler/tests/check/pass.

- **C code can call a program back (#289, first half).** The `export fn`s of an ordinary program
  (`build`, `run`, `test`) are defined as `eider_<name>` for the C code it links, as `build --lib`
  always did for a library; before, C that named one failed to link (`undefined reference to
  `eider_host_add'`). A trap in a callback ends the process, even when the program called C inside a
  `Task.catch`, because leaving over C's frames would leave C's work half done; a wait in a callback blocks
  the thread. The symbols are weak, so a program that links C code with an `eider_<name>` of its
  own is linked as it was. A callback can't reach the program's state: a context value that goes
  through C and back, and List parameters for exports, are the other half of #289 and are not in
  this release. See "Calling back into a program" in docs/site/guide/ffi.md. Tests:
  `tests/export/callback`.
- **`build --lib` passes `EIDER_CFLAGS` to the link of the shared library (#289).** `-L<dir>` in it was
  ignored there, so `build --lib -l name` with a library outside the system's directories made the
  `.a` and then failed with `cannot find -lname`.

### Packages and tools

- **`eider-pkg fetch` is fast on big packages (#293).** With an SDK of 459 generated modules
  (115 MB of source) every fetch took minutes and 2 GB of memory, also when nothing had changed.
  A fetch that changes nothing now takes under a second and 15 MB; the first one with a new
  version of such a package takes about ten seconds and under 1 GB (8 processors), besides the
  download. The content hash (`eider-pkg hash`, and what `fetch`, `vendor`, `vet` and
  `EIDER_PKG_OVERRIDE` compute) is some 200 times faster and gives the same values, and
  `eider.lock` does not change. The question what a package uses is asked of the compiler in
  parts of about 4 MB of source, up to 8 at a time, and the answer is kept in
  `$EIDER_HOME/caps/`, named by the hash of the compiler and of the sources. Nothing is checked
  less: every file of every git package is still hashed on every fetch, a kept answer can only
  confirm the grants `eider.toml` already has (the compiler is asked again before a grant is
  changed or an error reported, and for `add`), and a build still computes the uses from the
  sources. docs/site/tooling/eider-pkg.md, "The store"; docs/compiler.md, "C8.125".

### Documentation

- **The sign and payload of a NaN are unspecified (#281).** `(0.0 / 0.0).to_bits()` can differ between
  a debug and a release build, and between targets; IEEE 754 leaves them open and so does Eider.
  Nothing changes in what programs do. See docs/site/reference/types.md, "Floating point".

## 0.10.5

### Compiler

- **A constant List of plain data is a table in the program, read in place (#272).** A
  `comptime` constant whose value is a List of integers, bools, text, tuples, arrays, enum
  values, records without `Drop`, or Lists of these (`const PRIMES: List[u32] = comptime
  sieve(1000)`, a `List[Range]`, a `List[(str, List[u16])]`) was built again at every use:
  allocated, filled, and freed. It is now laid out in the program's read-only data when the
  program is built, and a use reads it there: no allocation, no copy, no reference count, and
  indexing and `len` cost what they cost on any List. Nothing changes in the language or in
  what a program prints. The table is an ordinary `List[T]`: it can be passed, stored in
  records, and read from several tasks, and a copy that is changed is copied at that moment,
  as a List with a second holder always was. Lists with a `Box`, a `Map` or a record with
  `Drop` inside, and constants that are a String or a record outside a List, are built at
  each use as before. See docs/site/reference/comptime.md, "Structured values".

### Standard library

- **`std/unicode` builds faster and is smaller (#272).** Its tables were generated functions,
  trees of comparisons; they are constant Lists of sorted ranges now, found by a binary search.
  Every function gives the same result for every argument. For a small program that uses the
  module, clang's time on the tables at `-O2` falls from 1.1 s to 0.04 s, a build with a warm
  cache from 1.6 s to 0.65 s, and the binary from 444 KB to 351 KB.
- **`std/regex`: Unicode classes (#38).** `\p{L}`, `\p{Lu}`, `\p{Greek}` and the other general
  categories and scripts of Unicode 16.0.0 are part of the syntax, with RE2's forms and RE2's
  names: `\pL` for a one-letter name, `\P{Greek}` and `\p{^Greek}` for every other character,
  `\p{Any}`, and all of them inside a bracket class (`[\p{L}\d_]+`, `[^\p{Greek}]`). The names
  are the one- and two-letter categories (`L`, `Lu`, `Nd`, `Zs`...) and the 170 script names of
  the Unicode Character Database (`Latin`, `Han`, `Old_Italic`, `Common`...), spelled exactly;
  as in RE2 there are no long names (`Letter`), no aliases and no `Cn`. Until now every `\p`
  was a compile error; a name that is none still is ("invalid or unknown Unicode class name",
  the same `UnicodeClass` kind, whose text has changed). No pattern that compiled before
  matches differently, and matching is linear as before: a class is ranges of the compiled
  pattern, searched like any other. `(?i)` still folds the ASCII letters only, so
  `(?i)\p{Lu}` is the upper-case letters and `a` to `z`. The tables are a new generated module,
  std/regex_data.ei (11.8 KB of read-only data, written by `scripts/gen-unicode.py` from
  UnicodeData.txt and Scripts.txt), which every program that uses std/regex now carries: a
  small one grows by about 17 KB (232 KB to 250 KB) and builds 0.05 to 0.1 s slower, with or
  without a `\p` in its patterns, because a pattern is compiled when the program runs.
  Compiling `\pL+` takes about 60 microseconds; matching it costs what `[A-Za-zÀ-ÿ]+` costs.
- **`std/unicode`: full case mapping (#271).** New functions beside the simple ones, which give
  what they gave: `to_upper_full`, `to_lower_full`, `to_title_full`, `fold_case_full` and
  `eq_ignore_case_full` are the default case algorithms of the Unicode Standard (section 3.13)
  with the data of SpecialCasing.txt and CaseFolding.txt for Unicode 16.0.0. One character can
  become several (`ß` to `SS`, `ﬁ` to `FI`, `ŉ` to `ʼN`, `ᾳ` to `ΑΙ`), a `Σ` at the end of a word
  lowercases to `ς` (Final_Sigma, with apostrophes, marks and the other case-ignorable
  characters passed over), `to_title_full` capitalizes the first cased character of each
  UAX #29 word segment and lowercases the rest, and the full folding makes `Straße`, `STRASSE`
  and `straẞe` equal. `eq_ignore_case_canonical` also takes canonically equivalent texts as
  equal. `to_upper_lang`, `to_lower_lang` and `to_title_lang` take a `CaseLanguage` (`Root`,
  `Lithuanian`, `Turkish`, `Azerbaijani`) for the language lines of SpecialCasing.txt: the
  Turkish and Azerbaijani dotted and dotless i (`I` to `ı`, `i` to `İ`), and the Lithuanian dot
  kept under an accent. The language is always an argument; nothing reads the environment.
  `is_cased`, `is_case_ignorable` and `is_soft_dotted` are the properties the rules use. Not
  provided: the Turkic folding and language rules that are not in SpecialCasing.txt (Dutch
  `IJ`, Greek uppercase without accents). The data is one more table of std/unicode_data.ei
  (104 rows, 2.7 KB; `scripts/gen-unicode.py` now also reads SpecialCasing.txt). A small
  program that imports std/unicode and calls none of this grows by 8.7 KB (341 KB to 350 KB;
  without optimization 435 KB to 448 KB), and its build is within 0.05 s of what it was.
  tests/std/unicode_case.ei checks every line of both files and every other scalar value.

## 0.10.4

### Compiler

- **Reading out of a collection no longer copies where the copy can't be seen (#11).**
  `match m.get(k) { Some(v) => ... }` and `if let Some(v) = m.get(k)` (the same with
  `xs.get(i)` and `b.get()`) read the value inside the Map, List or Box when no guard, arm or
  argument can write that variable. `b.get().name`, `xs.get(i).tags[j]`, `m.get(k).is_some()`
  and other methods without arguments copy only the part they use. The variable of a `for`, the
  bindings of a `for` pattern and the bindings of a pattern over a fresh value read their value
  in the loop's snapshot or the temporary. No program changes meaning: where a write is possible
  the copy is made as before, and `mut` bindings still own a copy. A `get` of a value that has a
  `Drop` of its own anywhere in it (or holds a Task, Chan, Mutex, Ref, function or dyn value) is
  always copied as before, so no `drop` runs earlier. On 300-byte records with five owned
  fields: `match m.get(k)` about 130 ns to 19, `for x in xs` about 39 to 0, `for (k, v) in m`
  about 155 to 70, `b.get().field` about 39 to 0. Not changed: `let v = m.get(k)`, a `get`
  passed as an argument, `opt.unwrap()`. A Map indexed as a place (`m[k]`) and functions that
  return a reference are designed for a later minor release (docs/design/projections.md).

## 0.10.3

### Standard library

- **Validation can report every field's errors in one read (#170).** A derived record stops at the first field it can't read (a nested record with violations, a value of the wrong kind, a missing member), so what is wrong with the fields beside it shows on the next try. Code that wants all of it reads through `serialization.all_errors(reader)`, a reader that wraps any format's own (`Customer.deserialize(serialization.all_errors(json.deserializer(doc, doc.root)))`; `serialization.from_value_all(v)` for a `Value`): `address.zip: must be at least 1000`, `age: must be at least 18` and ``missing field `email` `` then come in one `Error`, in field order, at every level of nesting. A value that reads costs what it did; only a failed read looks at the fields a second time, and fields with a `with` adapter or `flatten` are not read again. Nothing changes for a read that does not ask: the errors of `json.from_string`, `toml.from_string` and `serialization.from_value` are what they were in 0.10.2, and eider-json and eider-toml work unchanged. See docs/site/guide/json.md, "Validation".
- **`fs.read_text` and `fs.write_text` (#5).** `fs.read_text(path)` gives the file as a `String`, or an error that names the first byte that isn't UTF-8 (`cannot read notes.txt: not UTF-8 text at byte 2`); `fs.write_text(path, text)` writes a `str` or a `String`. Paths are bytes as in the rest of std/fs. The rest of #5 (paths and names given as a `str` or `String`, `error.Error` for `serialization.Error` and `child.StartError`) changes what existing programs mean and waits for a minor release.

### Compiler

- **A build of an unchanged program no longer runs the front end (#8).** `eiderc build`, `run`
  and `test` of a file record a *program manifest* in the cache (`man/`): every file the build
  read (sources, `std`, `core`, packages, embedded files, `eider.toml`, `eider.lock`) with its
  hash, and every place it looked and found nothing. The next build with the same eiderc,
  options, toolchain and directory reads those files again and, when nothing differs, takes the
  linked program from the cache; the C compiler, flags, C core and libraries are checked through
  the existing keys as on every build. Anything else is a full build, so the result is the same
  to the byte. A no-op build of eiderc itself goes from 0.85-0.90 s to 0.06-0.08 s on a local
  disk (1.13 s to 0.22 s on a network file system); a small program's is about a fifth shorter.
  `EIDER_MANIFEST=0` turns it off; `eiderc cache size` lists `man`, and `trim` and `clean` cover
  it. Not for `--lib`, `--wasm`, `--object` or `test --coverage`.

### Fixed

- **comptime (#276)**: a comptime constant that reads a structured comptime constant whose
  evaluation failed no longer crashes the compiler (`index out of bounds
  (compiler/interp.ei:415)`). A constant that uses a failed one, directly, through a function,
  another module or a generated import, now fails with it and reports nothing: the only
  diagnostic is the failed constant's E0807.
- **comptime (#276)**: `List.insert`, `remove`, `truncate`, `extend`, `swap`, `remove_range`,
  `slice`, `List.filled`, `Map.deterministic()` (same key order as the built program), `skip`
  outside a test and core/sys's `to_string`/`send`/`take` run at compile time, with the run-time
  results and traps. What is still not run says which builtin and where: "comptime evaluation
  can't run `Task.catch` (app.ei:12)". docs/site/reference/comptime.md, "What runs", lists every
  builtin and the reason for each one that is left out (floats and float formatting,
  `Task.catch`, threads, `dyn`).
- **Newly rejected: a float literal at comptime.** A float literal used without a float variable
  (`comptime 1.5 < 2.5`, `comptime "{1.5}"`, `comptime (2.75 as i32)`) was evaluated to a wrong
  value (`false`, `"Ok"`, `0`); it is E0807 like every float at compile time.

### Packages and tools

- **eider-pkg reads eider.toml as typed records (#174).** Through eider-toml 0.10.1's document
  tree, which now gives every value's line, as eider.lock has been read since 0.10.2;
  `eider-pkg vet`'s audits.toml and the `eider` launcher's config.toml too. Messages and their
  lines are unchanged for manifests that were refused before. `sandbox = true` under `[package]`
  is accepted (eider-pkg called it an unknown key).
- **`crypto`: `pbkdf2` and `scrypt` (#277).** `pbkdf2` (HMAC-SHA-256, -384, -512) and `scrypt`,
  computed by the backend's own functions, with `pbkdf2_supported`, `scrypt_supported`,
  `scrypt_memory` and the limit constants `PBKDF2_MAX_ITERATIONS`, `KDF_MAX_OUTPUT`,
  `SCRYPT_MAX_MEMORY`, `SCRYPT_MAX_WORK`. Parameters outside the limits are `BadLength`.
  `scrypt` is `Unsupported` on LibreSSL and on a FIPS module. No Argon2id: only OpenSSL has
  one. Additions only; nothing existing changes.
- **A patch floor for the toolchain.** `eider = ">=0.10.3"` or `eider = ">=0.10.3, <0.12"` in
  eider.toml, for a package that needs what a patch release added. The compiler refuses an
  older toolchain with E0811 at the manifest (`needs Eider 0.10.3 or newer ..., but this
  toolchain is 0.10.2`), `eider` runs only an installed toolchain at or above the floor, and
  eider-pkg accepts the form. The plain form (`"0.10"`) and the ceiling (`<A.B`) are unchanged
  and take no patch. Toolchains 0.10.2 and older do not know the form and refuse it with E0811
  ("not a toolchain version or range").
- **Newly refused manifests** (all were accepted by accident): `package.description`,
  `crypto.provider` and `build.target` that are not strings, and a `package.sandbox` that is not
  a boolean; invalid TOML that the old reader let through (a table defined twice, a key defined
  as both a value and a table, a control character in a string or comment, an integer with a
  leading zero); a quoted key with a dot in it (`"deps.x".path`), which was read as
  `deps.x.path`. A manifest stays in the TOML the compiler's own reader takes; audits.toml and
  config.toml can use all of TOML 1.0. Removing eider-toml's flattened API waits for a minor
  release.

### Libraries

- Four new first-party libraries, each in its own repository at 0.10.0 and now part of the
  sibling checks (`scripts/check-tools.sh`, `scripts/version.sh`): eider-tracing (#215),
  eider-kv (#232), eider-auth and eider-template (#121). Nothing in the toolchain depends on
  them.

## 0.10.2

### Bugs and rough edges

- **`Enum.Variant` works everywhere (#6).** `Shape.Circle(3)` (a variant with a payload, named through its enum) compiles; before it was E0115 "no method". `shapes.Shape.Dot` and `shapes.Shape.Circle(3)` work for an enum of an imported module, as values and as patterns, and so does `Shape.Dot` inside that module; before these were E0114. `shapes.Circle(3)` stays the short form.
- **`x /= 0` and `x %= 0` are compile errors (#6)**, E0502, as `x / 0` always was. Before, they compiled and trapped when run.
- **`?` in a closure without a block body (#6).** `|x| Ok(parse(x)? + 1)` compiles when the closure's return type is known (it is passed or bound as a fn type): the `?` returns from the closure. Without a known return type it is E0409 with the fix; before, both were "not yet supported".
- **An `extern` or `unsafe` function is not a value (#6; decision C948).** `let f: fn(i32) -> i32 = abs` for an `extern "c" fn abs` is E0802 with the fix (a closure that calls it in an `unsafe` block); before it was "not yet supported".
- **A trap during compile-time evaluation names the file (#6).** `comptime evaluation of C failed: ... index out of bounds (app.ei:12)`; before, the entry file was called `program`.
- **Two libraries with a record of one name in one C file (#6).** A library header's record `Point` is `R_Point`; a C file that defines `EIDER_<NAME>_PREFIXED` before including `<name>.h` gets `<name>_R_Point` instead, so the headers of two libraries that both export a `Point` can be included together. Nothing changes for a file that doesn't define the macro.
- **WebAssembly: unsigned results are unsigned (#6).** The generated loader returns a `u32` as a number up to 2^32-1 and a `u64` or `usize` as a BigInt up to 2^64-1; before, values in the top half came back negative.
- **WebAssembly: typed host imports (#139).** A module's `extern "c"` functions are declared in the `.d.ts` (`EiderImports`) with their TypeScript signatures, `load` requires them, and a missing one is a `TypeError` naming it instead of the engine's `LinkError`. Documented in docs/site/guide/wasm.md, "Host imports".
- **WebAssembly: an unresolved core import is a build error (#151).** A module that needs a function of the native C core which a module does not have no longer builds and fails at load: `build --wasm` reports E0806 and names the functions.

- **The idle-connection benchmark's stall at 262,074 connections is explained (#185).** It was the kernel's connection-tracking table (`nf_conntrack_max`, 262,144 by default), which holds an entry per connection wherever a firewall rule tracks connections, loopback included; the runtime had not reached a limit of its own. Without tracking, 300,000 idle connections open in 9 s. `scripts/idle-bench.sh` now prints the table's size and names it when a stall fills it, and docs/runtime.md "Tasks: measured" says what a server with more connections than that has to set.

### References and handles

- **Grants are checked per reachable module (#60).** A package's grant to a dependency (`uses = [...]` in `[deps.<name>]`) now has to cover only the modules of the dependency that the package's own code can reach: the ones it imports, what those import inside the dependency, and modules holding an `impl` for a type or trait of those. Before, it had to cover everything the whole program loaded of the dependency, so a pure package that imported `http`'s types had to grant `net, io, clock, threads` because the application used `http.server`. Existing grants stay valid; ones that are no longer needed can be removed.

- **A package can write a typed handle for its own C resource (#193; decision C949).** `fn drop(inout self) uses ffi` is accepted in an `impl Drop`: the package releases its C resource there, once, when the last holder goes, and the code that holds the value needs neither `ffi` nor `unsafe`. Any other capability on `drop` stays E0606. Before, only std's `fd.Owned` could do this, and a library had to offer an explicit `close`. See docs/site/reference/unsafe-contract.md, "Owning a C resource".


- **Mutable aliases through heap memory are pointers (#157; decision C950).** `let mut o = orders[i]` and a `mut x` pattern binding into a List element, a Box or a record with its own `Drop` were the place computed again at each use: a bounds check, a copy-on-write test and the address, at every read and write. The alias is now one pointer, made unique where it is bound and again after a statement that could have shared the buffer (a call, a copy). Nothing changes in what a program prints; a loop that updates several fields through an alias runs faster (`tests/bench/alias.ei`: 390 ms to 233 ms). This closes #1.

- **Two lints for hidden costs of the memory model (#11).** `eiderc lint` now reports `escape_copy`: a write that copies a whole buffer because the variable's value was stored, passed on or is being iterated, and the two values still share it (the finding names the line of the copy; the usual fix is `.take()` where the value is stored). And `ref_cycle`: a record or enum that can hold a `Ref` leading back to a value of its own type, whose cycles are never freed. Both are warnings by default and can be set in `[lints]` or silenced with `@[allow(...)]`. Accessors that return a reference (the third part of #11) are still open.

- **Soundness** (docs/design/soundness-policy.md, S0; #273). Four shapes of accepted program used memory after it was freed. All are older than 0.10.2 (the first two are in the 0.8.2 sources; the first version was not determined).
  (1) An operand read before a later operand of the same expression that takes `inout` of the same variable was read without a count outside calls of declared functions: the receiver and arguments of builtin methods (`xs.contains(f(inout xs))`, `slice`, `get`, `fold`, `map`, `Map.get`, `String.byte`, …), of `Ref`, `Mutex`, `Chan` and `dyn` methods, a call through a fn value, tuple, List and array literals, comparisons, and a declared call whose later argument holds the call inside a tuple, a literal, an index, a field or an interpolated string. The earlier operand is now a snapshot when a later one can write its variable, dropped when the expression ends; a handle receiver is read after such arguments.
  (2) A `dyn` method with `inout self` wrote in place without copy-on-write and was not a write for the protection rule; it is now a write of the place like a static method (E0308 while a reference is used later, E0301 when an argument reads the receiver).
  (3) A `match` guard that writes the place its arm's bindings refer to is now E0308.
  (4) The `inout` place of a call through a fn value is now bounds-checked and un-shared.
  Programs with none of these shapes compile to the same code. Newly rejected: a `dyn` `inout self` call or a guard's write while a reference to the same place is used later; bind a copy with `.copy()`. Tests: `tests/safety/run/s7_operand_snapshot_*.ei`, `tests/safety/run/s9_dyn_inout_self.ei`, `tests/safety/fail/s9_guard_frees_the_payload_its_arm_binds.ei`, `tests/run/fn_value_inout_bounds.ei`.

### Standard library

- **vsock sockets in `std/net` (#231).** `net.vsock(cid, port)` is an `AF_VSOCK` address (`VSOCK_CID_ANY`, `VSOCK_CID_HOST`, `VSOCK_CID_LOCAL`, `VSOCK_PORT_ANY`; `vsock_cid`, `vsock_port`). `net.vsock_connect(cid, port)` connects a stream to a guest or the host and `net.vsock_listen(port, nonblock)` listens; `stream.connect_by(net.vsock(cid, port), dl)` and `stream.accept_by` give deadlines and parked tasks as for TCP. Linux only (core/ABI.md: family 40 in the address format).

- **Linux namespaces, TUN/TAP and rtnetlink in std (#245; decision C951).** Three modules let a program set up rootless networking itself instead of running `unshare`, `nsenter` and `ip`. `std/namespace`: `start(argv, options, kinds, as_root)` runs a program in new namespaces (the child leaves ours between fork and exec and maps its own user id, to 0 if asked), `socket_in` makes a socket inside another network namespace, `unshare` and `setns` are the raw calls. `std/tun`: `open(name, Tap or Tun, options)` creates or attaches an interface (no_pi, persistent, multi-queue, vnet_hdr, non-blocking) and returns its descriptor and name. `std/netlink`: `links`, `link_by_name`, `add_bridge`, `add_veth`, `delete_link`, `set_up`, `set_down`, `set_master`, `set_netns`, `add_address`, `remove_address`, `addresses`, `add_route`, `routes`, plus the message builder and parser. All of it needs the new capability `sysadmin`, separate from `net`. A namespace belongs to a thread and tasks move between threads, so there is no "run this closure in that namespace": `netlink.open_in`, `tun.open_in` and `socket_in` make the descriptor on a thread of the core's own, and `unshare`/`setns` are for `main` before the first `spawn` (a user namespace only through `start`). Core: `ec_unshare`, `ec_setns`, `ec_spawn_ns`, `ec_netlink_open`, `ec_sock_open_in`, `ec_tun_open`, `ec_tun_persist` (core/ABI.md "Namespaces", "TUN/TAP", "Netlink"); `-ENOSYS` outside Linux. nftables is not included.

- **`std/btree`: `BTreeMap[K: Ord, V]`, an ordered map (#56).** A B-tree (7 to 15 entries per node): `get`, `insert` and `remove` in O(log n), entries in key order (`keys`, `values`, `entries`, `iter`, `for (k, v) in t`), `first`/`last`, `pop_first`/`pop_last`, `lower_bound`/`upper_bound`/`floor`/`below`, and `range(lo, hi)`, `from(lo)`, `until(hi)`. A value like the other collections: a copy shares the nodes and the first write copies only the path it changes. Equality, order, hash and printing go by the entries.

- **`std/sync`: `RwLock[T]`, `Once` and `OnceCell[T]` (#56).** `sync.rwlock(v)` gives many readers or one writer access through closures (`read`, `write`, `update`, `get`, `set`), writers first. It keeps one replica of the value per reader slot (4, or `rwlock_of(v, n)`), because no value can be reached by two threads at once: a read copies nothing, a write copies the value into the other replicas, so it is for small, read-mostly state. A contained trap in a write closure poisons it (`reset(v)`); one in a read closure does not. `sync.once()` runs a closure once across tasks (`call_once`; the others wait until it has finished); `sync.once_cell()` is a value computed once (`get_or_init`). Waiting tasks are parked.

- **`std/unicode`: normalization, segmentation, case and properties (#39).** A new module for Unicode 16.0.0: `nfc`, `nfd`, `nfkc`, `nfkd` and `is_nfc`... (UAX #15, with the quick check, so normalized text costs one pass and no allocation); `graphemes`, `grapheme_boundaries`, `grapheme_count`, `grapheme_iter` (extended grapheme clusters) and `words`, `word_segments`, `word_boundaries` (UAX #29); `to_upper`, `to_lower`, `fold_case`, `eq_ignore_case` and the per-code-point forms (simple mappings: one character to one character); `category` and `is_alphabetic`, `is_numeric`, `is_whitespace` and the other property predicates; `trim` for Unicode white space. No capabilities. It passes every line of the Unicode conformance files NormalizationTest.txt (19965), GraphemeBreakTest.txt (1093) and WordBreakTest.txt (1826), which run in the std tests. The tables are std/unicode_data.ei, generated by `scripts/gen-unicode.py` from the Unicode Character Database (© Unicode, Inc., Unicode License V3); importing the module adds about 250 KB to a program and about a second to an uncached optimized build. Not included: full and language-specific case mapping, and locale-aware formatting of numbers and dates, which needs CLDR data and is tracked separately.

- **`std/regex`: regular expressions in linear time (#38).** `regex.compile(r"(?P<key>\w+)=(\d+)")` gives a `Regex` with `is_match`, `find`, `find_all`, `captures` (groups by number and by name), `replace` and `replace_all` (`$1`, `${name}`), `split`, and `regex.escape`. The syntax is a subset of RE2's (classes, Perl and POSIX classes, anchors, `\b`, named and non-capturing groups, non-greedy repetition, counts up to 1000, the flags `i`, `m`, `s`, `U`), and matching is a Pike VM with RE2's leftmost-first results: there is no backtracking, so a search takes time proportional to the pattern's size times the text's length whatever the pattern. Backreferences and lookaround are refused, as in RE2; so are Unicode classes (`\p{...}`) and `\C` for now, and `(?i)` folds ASCII letters only. A bad pattern is an `Error` with a kind and the byte offset. The module needs no capability. Its tests include the log of RE2's own search tests (856 patterns, 3,416 results; tests/std/regex_re2.ei).

### Task runtime

- **Dropping a running `task.Pool` shuts it down (#53; decision C952).** When the last copy of a pool goes, its queue is closed, the queued jobs run and the workers are joined; before, the program waited forever at its end. Dropping the last copy inside one of the pool's own jobs is still a mistake (the worker would wait for itself; docs/runtime.md "Known limits").
- **Timers and deadlines to the nanosecond (#53; decision C952).** Waits in the event loop, on descriptors and on parkers no longer round to milliseconds (`epoll_pwait2` and `ppoll`; on kernels before 5.11 they fall back to milliseconds rounded up, so a wait never ends early). New: `Deadline.timeout_ns()`, `poll.wait_ns`, and the core's `ec_*_ns` waits (core/ABI.md).
- **`Lock.modify_by(dl, f)` (#53).** Like `modify`, but gives `None` when the lock is not free by the deadline. It bounds the wait for the lock, not the closure.
- **File I/O from a task parks on io_uring when it has to wait (#41; decision C953).** On Linux, reads that miss the page cache, `fd.sync`/`fd.sync_data`, and writes that would wait or that go to an `O_SYNC`/`O_DIRECT` descriptor (`fs.read`, `fs.write`, `fs.append`, `fs.read_range`, `fd.read_at`, `fd.write_at`) park the task instead of blocking a scheduler thread. Reads of cached data and buffered writes that only copy into the page cache stay one system call. Where io_uring is missing or forbidden the system calls are used, and `EIDER_IO_URING=off` turns it off; `os.io_uring()` reports the state. Sequential `fd.read`/`fd.write` on files, opening and `stat` are still blocking system calls (core/ABI.md "Async file I/O" says why).

### Packages and tools

- **`eider.toml` can state a minimum toolchain (#269; decision C954).** `eider = ">=0.10"` accepts 0.10 and every later toolchain; `eider = ">=0.10, <0.12"` adds a ceiling, which is excluded; `eider = "0.10"` still means exactly 0.10.x. The compiler, eider-pkg, `eider` and scripts/version.sh read the same three forms, and `eider` runs the newest installed toolchain in the range. E0811 names the range and the toolchain; a value in no accepted form gets a message that lists them. When a package with a floor and no ceiling fails to compile on a newer toolchain, the first error in it carries a `note:` (`"note"` in `--json`) naming the floor and the toolchain. Toolchains before this release refuse a range, so a package that writes one needs 0.10.2 or newer. This repository's packages and the libraries keep the plain form for now.
- **eider-pkg's capability probe imports by name (#10; decision C955).** The probe that asks the compiler what a dependency uses is now a scratch package that imports the dependency's modules by name and finds them through an eider.lock, as every program does; no module is imported by file path. The registry is designed in docs/design/registry.md (index, checksum log, proxy, yanking, publishing from CI); nothing of it is built (#33).
- **eider-pkg reads eider.lock as typed records (#174).** Through eider-toml's document tree. A key of the wrong type in a lock is now an error that names it, where it was read as empty; unknown keys are still ignored. Manifest reading stays on the older API until eider-toml's document tree gives a node's line.

- **Coverage per function, and a minimum (#30; decision C960).** `eiderc test --coverage-functions` prints, before the per-file table, one row per function with the lines of it the tests ran (`shapes.ei:10  describe  2/4  50.0%`, and `never called`); methods are `Type.method`, the instances of a generic function are one function, and a closure's lines belong to the function it is written in. The lcov file (`--lcov`) now has the functions too (`FN`, `FNDA`, `FNF`, `FNH`). `eiderc test --coverage-min PERCENT` exits 1 when the total line coverage is below `PERCENT`, for a file or for a package's one report. Both imply `--coverage`. The per-file table is unchanged. `eiderc test --filter`, `--bench` and `--fuzz N` have tests of their own.

### Crypto backends

- **BoringSSL is a backend the scripts build and test (#65; decision C956).** `sh scripts/crypto-build.sh boringssl` fetches the pinned release 0.20261208.0 (commit and SHA-256 in core/crypto/boringssl/PIN) and compiles it with a C++17 compiler and `$CC` only, from BoringSSL's own source lists: no CMake, Go, Ninja or Perl. The glue built against it unchanged; SHA-3 is now on for BoringSSL (API version 45 and later). tests/crypto/run.sh and verify's crypto leg run it when it is built and skip it otherwise. A program on this backend also links libstdc++.
- **An opt-in FIPS build of AWS-LC (#66; decision C957).** `sh scripts/crypto-build.sh awslc-fips` fetches AWS-LC-FIPS 3.1.0, the archive and SHA-256 named in the security policy of FIPS 140-3 certificate #5314, builds it with AWS-LC's own CMake build (needs CMake, Go, Perl, make, C and C++ compilers, unzip), checks `bssl isfips`, and links the glue. All of tests/crypto passes on it. tests/crypto/fips-indicator.c records which operations the module counts as approved: AES-GCM with a caller-supplied nonce, ChaCha20-Poly1305, X25519 and BLAKE2b are not. Building the module this way does not make a deployment FIPS compliant; core/crypto/README.md "FIPS" says what the validation covers.

- **Cheaper spawn (#181; decision C958).** Task stacks come from slabs (one mapping for 32 stacks, a guard each), and a slab of ended tasks is unmapped whole; the stacks of the last 64 ended tasks are reused as they are. A child spawned by a task runs on the spawner's worker when the spawner waits for it, with no wake-up of another worker; a burst of new tasks costs one wake-up and the workers wake each other. Measured on 4 CPUs: one spawn and join from a task 0.4 to 0.6 us (was 3.3 to 4.5), release and join of 100,000 tasks 5.6 us each (was 12.5), warm spawn and join from the main thread 1.1 to 1.7 us (was 3.0), cold spawn 9.8 us (was 10.5: a new stack still costs an `mprotect` and a page fault). A task that spawns one child and computes on without waiting has it started on another worker up to about 2 ms later, once per worker.
- **`task.spawn_thread(f)`: a spawn on an OS thread of its own (#180; decision C959).** For code that blocks in a system call or a C library, uses C thread-locals, or computes for long. It returns a `Task[T]` like `spawn`, and a task that joins it parks. The cap on the threads the starvation guard adds (`EIDER_WORKERS_MAX`, default and maximum 256) is now tested and documented.
- **Tasks on AArch64 switch with assembly, also on musl (#179).** x19 to x30, d8 to d15 and the stack pointer, with no signal-mask system call per switch, instead of ucontext; so a static musl AArch64 program has tasks too (#226). tests/core/run.sh runs the task tests as an x86-64 musl program and builds and runs them for AArch64. The kqueue reactor for macOS and the BSDs is not part of this.

### Compiler and build

- **Fewer hidden copies at calls (#270).** In `f(c, g(x))` the compiler copied `c` whenever a later argument held a method call or an `inout`, in case it wrote `c`, and kept the copy to the end of the block, so the next write to a part of `c` copied that part. The copy is now made only when the later argument can reach the same variable (a method on it, an `inout` of it, or one through a reference), and is dropped when the call returns. The compiler's own source had seven such copies of its whole state; `eiderc lint` now reports none, and checking the compiler is about 5% faster.
- **Compiler speed (#8).** Loading asks the file system for a file's canonical path once per program instead of once per `import` statement (487 → 59 `realpath` calls for the compiler itself): on a network or bind-mounted file system `eiderc check` of the compiler goes from about 0.69 s to 0.45 s, and a no-op build from 1.55 s to 1.1 s. On a local disk a no-op build and `check` use 5–6% fewer instructions: a call collects its arguments' reads only when it borrows something and builds its label only for a diagnostic, a name's key takes one lookup instead of two, and the cut into units skips names its tables cannot hold. The compiler's output is unchanged, byte for byte.

### Cross builds

- **AArch64 static programs build, and a cross build finds its C library (#226).** `eiderc build app.ei --target aarch64-linux-musl` on an x86-64 machine builds a static AArch64 executable; before, the link stopped at `unable to find library -lgcc`. When clang does not find a musl for the target by itself, the driver looks for one in the layouts of Fedora, Debian, Arch, Alpine and musl cross toolchains, under `$EIDER_SYSROOT` or on the machine, with the kernel's headers, if any, and the compiler runtime (compiler-rt's builtins or libgcc), and links naming them. A machine that lacks a part is told which one before anything is compiled. The build host needs clang, lld, musl and the compiler runtime for the target, all distribution packages; zig is not needed. docs/site/tooling/cross.md has the packages and a recipe that needs no root. Programs built against Fedora, Alpine and Debian sysroots (threads, channels, atomics, floats) were run under `qemu-aarch64`; the Arch layout is untested.
- **A default target in `eider.toml` (#226).** `[build] target = "x86_64-linux-musl"` makes `build` and `emit-llvm` build the package's programs for that target; `--target <triple>` goes before it and `--target host` builds for this machine. `run`, `test`, `check` and the library builds do not read it. eider-pkg accepts the key.
- **A cross build's test program refuses the machine's glibc (#226).** A clang that fell back to the host's glibc for a musl target could link a glibc program under a musl triple; that is now an error naming the cause. The C core does not need the kernel's headers: it includes them when the sysroot has them and writes the few numbers it uses (netlink, TUN/TAP, the sandbox's filter) out itself when it has not, so a musl sysroot without them keeps building.
- **The build cache keys a cross build on the sysroot's C library (#34).** A sysroot whose `libc.a` changed in place is no longer a cache hit. `tests/cross/run.sh` now tests that a target's cache entries are apart from the host's and from another sysroot's, on any machine with clang.
- **Docs: what differs in a static musl binary (#226).** Names without NSS, thread stack sizes (only threads a C library creates get musl's 128 KiB), the allocator. `--target` and `EIDER_SYSROOT` are in the compiler page's tables.
- **Freestanding targets assessed (#42).** docs/design/freestanding.md: what a bare-metal build needs, what compiles today for riscv32, riscv64 and thumbv7m, and the work in order. Nothing is implemented.

### Runtime sandbox

- **A runtime sandbox, opt-in (#84).** `eiderc build|run --sandbox` (or `sandbox = true` under `[package]` in `eider.toml`; `--no-sandbox` overrides it) makes the program confine itself, when it starts, to the capabilities its `main` declares: a seccomp filter for system calls and, where the kernel has it, Landlock rules for the file system and TCP (Linux on x86-64 and AArch64; elsewhere nothing is applied). Enforced: `fs`, `net`, starting processes (`io`, `fs` and `net`) and `sysadmin`; `io`, `clock` and `threads` are what the runtime itself needs and are not. A refused call ends the program with ``eider: runtime error: sandbox: system call socket needs capability `net`, which `main` does not declare``, exit 101. A program with unmanaged code outside core and std, or one that can start other programs, is confined more coarsely. `EIDER_SANDBOX=off` turns it off at run time, `strict` refuses to start when the kernel lacks a layer, `report` prints what was applied. A sandboxed program uses io_uring only with both `fs` and `net`, and runs with `no_new_privs`. Without the flag nothing changes. Design, limits and open questions: docs/design/runtime-sandbox.md.

## 0.10.1

- **A destructuring `let` takes an `if`, `match` or block on its right side (#267).** `let (a, b) = if c { f() } else { (0, 0) }` and `let Some(x) = match k { ... } else { return }` compile, as a plain `let x = if ...` always did. Before, the pattern form was E0103 and needed a name for the value first.
- **The build cache links again when a C library changed (#265).** The key of a linked program now holds the contents of the libraries it links: for each `-l<name>` (from the command line, `EIDER_CFLAGS` or a package's `[ffi] libs`) the `lib<name>.so` or `lib<name>.a` found along the `-L` directories, and any `.a`, `.o` or `.so` named by path. Before, only the names were in the key, so after a C library was rebuilt `eider build`, `run` and `test` kept using the program linked with the old one, and tests ran against C code that no longer existed. System libraries the linker finds itself are still known by name.
- **A cross build that can't work says so at once (#263).** `eider build --target <triple>` first compiles and links a small C program with the build's own compiler, flags and `EIDER_SYSROOT`. When that fails it stops before the front end runs, shows the C compiler's error, says which part is missing (the target's headers, lld, its C library or its compiler runtime) and points to docs/site/tooling/cross.md. Before, the first sign was a glibc header error from the C core after the whole program had been compiled.
- **`build --object`, also for `aarch64-linux-gnu` and `x86_64-linux-gnu` (#263).** `eiderc build app.ei --object --target aarch64-linux-gnu -o app.o` compiles the whole program to one object file and links nothing, so the build machine needs only clang. The object is linked with the C core on the target machine (three `cc` commands; cross.md, "An object to link on the target"). This is the route hatchd used by hand to get an arm64 binary from an x86-64 machine. Shipping a sysroot for the static musl targets stays with #226.
- **Byte strings: `b"..."` (#266).** A literal of type `List[u8]` that takes every byte: `b"arm,pl061\0arm,primecell\0"`. `\0` and `\xNN` (`00` to `ff`) are that byte, the other escapes are as in a string, and nothing interpolates (`{` is a byte). `str` and `String` keep their rule (no NUL). Before, `b"x"` was a syntax error, so no program changes meaning. A `comptime` function can now also use an embedded file's bytes (the same builtin was missing from compile-time evaluation). See docs/site/reference/lexical.md, "Byte strings".
- **`sys.ARCH` and `sys.OS` (#264).** `import core.sys` has two `str` constants for what the program is built for: `sys.ARCH` is `"x86_64"`, `"aarch64"` or `"wasm32"`, `sys.OS` is `"linux"`, `"macos"` or `"none"` (WebAssembly). The compiler fills them in, and with `--target` they name the target. Pure code can read them, and `comptime if sys.ARCH == "aarch64" { ... }` compiles only the branch for the target, so a program no longer runs `uname` or calls C to ask.
- **An `assert` message can be any `str` or `String` expression (#268).** `assert n == 4, "expected 4, got {n}"` works; before, only a plain string literal was accepted ("expected message string"). The message is evaluated only when the assertion fails. Any other type is E0401.

## 0.10.0

- **Soundness** (docs/design/soundness-policy.md, S1): before 0.10.0, when a task ended the runtime readied the tasks joining it after it had released the join lock. A joiner that a pending wake-up had already woken (one left over from a wait with a deadline) could by then be joining a second task, and the late write to its link dropped the joiners behind it in that task's list (they never woke) or touched a task that was already freed. Present since the lightweight tasks were added (the first version that has it was not determined). The joiners are now readied under the lock, as a channel's waiters are. Found by ThreadSanitizer in eider-http's server test, about once in 200 runs. Test: `tests/safety/run/s11_join_after_early_wake.ei`, also run under ThreadSanitizer.

- **Generators (#259; decision C943).** `gen fn count(n: i64) -> i64 { ... yield i ... }` declares a function that gives a lazy sequence: its body runs to the next `yield` each time a value is asked for. A generator is a plain value (a compiler-made state record: no allocation, no thread; it works in `--wasm` builds and at compile time), it is a `std/iter` `Seq` (`map`, `filter`, `take`, `collect`, ...), and a `for` loop takes it directly. A `for` loop now takes any `Seq` (`for x in iter.range(0, 9).filter(...)`), so `.each()` is no longer needed. With `uses`, a generator is an `Iter` for `for` loops. New error E0834 for what a generator's body can't do (`return value`, `defer`, `yield` in a closure). `gen` and `yield` are words only in these positions. See docs/site/reference/generators.md.

- **Reflection over methods (#154; decision C942).** `comptime for m in methods(X)` goes over the methods of a trait, a `dyn Trait` or a type's own impls: `m.name`, `m.index`, `m.params`, the result type `m.Result`, the parameters with `fields(m)` (`p.name`, `p.Type`), and `x.[m](args)` calls the method, typed like a written call; `x.[m](comptime for p in fields(m) { ... })` gives one argument per parameter. Attributes can now be written before a method of a trait or an impl and are read with `attr[A](m)`. A function type has `fields(F)` and `F.Result`. With these a library registers every method of a service trait (routes, RPC handlers) without a generated module; declaring methods (a client stub) is still a generated module's job. See docs/site/reference/reflection.md "Methods".

- **A `str` constant can be computed text (#230).** `const SIG: str = comptime describe(...)` now accepts an expression that builds a `String`: its text becomes the constant's literal, usable wherever a `str` is (arguments, patterns, other constants, attribute values). Before, a comptime function had to return a `str` it could not build, so computed text could only be a `String` constant.

- **Range types (#260; decision C941).** `type Port = distinct u16 range 1..=65535` declares a distinct integer type whose values lie in the range. A literal or constant expression out of range is a compile error (E0501); `Port.try_from(n)` checks a run-time value and gives an `Option[Port]`; arithmetic on a ranged value gives the base type, so nothing is checked per operation. `n as Port` needs a constant, `p += 1` is refused, a ranged type has `Default` only when 0 is in its range, and it can't come in from C unchecked. Also: associated functions of a distinct type's own `impl` can now be called as `Metres.new()`.

- **An `Atomic` frees itself; `std/atomic` has no `free` (#51; decision C940).** The cell behind an `atomic.Atomic` is freed when the last copy of the handle goes, on whichever thread that happens, so a forgotten `free` can't leak one and a too-early `free` can't break another holder. `a.copy()` is another handle to the same cell. **Breaking:** delete `x.free()` calls on atomics (the compiler reports each as E0115). The `Atomic` record gained a field (`own`); code that built one by hand from a number (`atomic.Atomic(h)`) no longer compiles.

- **`Chan.try_recv`, `Chan.recv_timeout` and `Mutex.modify` (#52; decision C939).** `c.try_recv()` gives the oldest queued value or `None` without waiting; `c.recv_timeout(ms)` waits at most `ms` milliseconds (a task parks with a timer, a thread waits on the channel's condition variable). `m.modify(f)` takes `f: fn(inout T) -> R`, runs it on the Mutex's value in place under the lock, and returns its result, so a read-modify-write that reports something is one call. `update`, `recv` and `std/sync`'s `Lock` are unchanged. Runtime: `ei_chan_recv_timed`.

- **Attributes on a variant's payload fields (#173).** `| Rect(@[check(min = 1)] @[serialization(name = "width")] w: i64, h: i64)`: a payload field takes attribute groups as a record's field does, named or positional. `attr[A](f)` and `has_attr[A](f)` read them over `fields(v)`, and a derived `Serialize`/`Deserialize` applies `name`, `with` and `@[check(...)]` to them (violations are reported together, at `Rect.width`). `skip`, `default` and `flatten` do not apply: a variant is built from all of its fields. The workaround of a record payload is no longer needed.

- **Float attribute keys, and float bounds for `check` (#171; decision C938).** An `attr` declaration may have `f64` keys (`attr scale { by: f64 = 1.0 }`); the value is a float literal or constant, `attr[scale](f).by` is an f64, and `comptime if` compares it (`< 0.01`). `check` has four new keys for `f64` fields: `fmin` and `fmax` (inclusive) and `above` and `below` (exclusive), so `@[check(above = 0.0, fmax = 0.5)]` can be said; the violations read "must be at most 0.5", "must be greater than 0.0". `min` and `max` stay integers. A float bound on a field that is not a number is E0822, as `min` on text is.

- **A named function with `inout` parameters is a fn value (#3).** `fn bump(inout c: Counter) -> i64` can be passed where a `fn(inout Counter) -> i64` is expected, or bound with `let f: fn(inout Counter) -> i64 = bump`; it was E0304, and the callback had to be a closure. Its `inout` parameters are part of its type as a value: where the expected fn type differs, the error is E0401. A `Ref` in an `export fn` signature is E0803 (C) or E0806 (WebAssembly), like the other handles; that was already so, and is now tested.

- **A constant can't share a name with a variant (#77).** `type E = | A | B` with `const A` in the same module was accepted, while `fn A()` was E0107. A variant's name is a value's name, so both are now E0107 "`A` is already defined". Rename the constant or the variant.

## 0.9.1

- **`install.sh` and `eider` need no GitHub token (#261).** Both stopped with "no GitHub token: klxdev/eider-lang is private" on a machine with no `GH_TOKEN`, `GITHUB_TOKEN` or `gh` login, although the repository is public. They now download anonymously, and use a token when there is one (GitHub allows a machine without one 60 API requests an hour; a private repository named by `EIDER_RELEASES` still needs one). A 403 or 429 says the rate limit may be the reason, and a 404 without a token says a private repository needs one. Installing is now `curl -fsSLO https://github.com/klxdev/eider-lang/releases/latest/download/install.sh && sh install.sh`. The `eider` of 0.9.0 still asks for a token: reinstall it with the new `install.sh`.

## 0.9.0

**The release key changed** (decision C937): releases from 0.9.0 are signed with key `533A12EDFCBCE054`; the secret half of the previous key was lost with the machine that held it. An `eider` older than 0.9.0 rejects them: reinstall once with `install.sh` (`eider self update` cannot). The key now lives in GitHub: a release is built as an unsigned draft (`sh scripts/ship.sh <version> --unsigned`) and the workflow "Sign release" signs and publishes it once the owner approves the run.

- **`eiderc build -o dir/prog` creates `dir`.** It failed with "cannot copy the program out of the cache" when the directory did not exist. `build --test`, which writes the test program `eiderc test` runs, is now documented; editors use both to start a debugger.
- **`eiderc interpret <file.ei>` (#117).** Runs a program's `main` in the compiler's own interpreter, the one that evaluates comptime constants, with no C compiler and no linker. It is what the playground uses to run programs in the browser, where the compiler is a WebAssembly module. `print` is the only effect; floats, `Drop`, files, the clock and tasks are refused with a message. `eiderc run` stays the reference.
- **The compiler checks large programs about 25 times faster (#8).** Passing a variable that owns memory and a computed value in one call (`f(xs, g(n))`) made a counted snapshot of the variable, and the next write to it copied its buffers. The snapshot is now taken only when a later argument can write the variable (an `inout` argument, a method call, a value form). Checking the compiler itself went from 18.6 s to 0.7 s; programs built with Eider avoid the same hidden copies.
- **Generated modules: `import name = comptime expr` (#227; decision C935).** The expression is a String of Eider source computed at compile time (it can read files with `embed`); the text becomes a module whose `pub` items are `name.item`. A library can turn a `.sql` file or a schema into records and typed functions without a separate generator step. The module sees the declaring file's imports, errors inside it quote the generated line, and `eiderc expand <file> --generated` prints the text.
- **A non-exhaustive `match` names every unhandled case (#208).** The message still gives the first; the help now lists the others (`also not handled: `Tri(_, _)`, `Dot``), so one edit can add all the arms. The compiler's editor API (`ide.analyze`) also reports the capabilities each call needs from its caller (`caps`), which eider-analyzer shows as hints.
- **`eider-pkg audit` and `eider-pkg vet` (#119; decision C934).** `eider-pkg audit [--db <dir>] [--json]` matches the versions in `eider.lock` against a local directory of advisories in the OSV format (`--db`, else `$EIDER_ADVISORIES`, else `$EIDER_HOME/advisories`; nothing is downloaded). When an advisory lists the affected functions, it is `reachable` only if the program can reach one of them, and `present, not reachable` otherwise, which does not fail the command; the compiler answers that with the new `eiderc reach <file.ei>`. Exit 0, 1 for a reachable advisory, 2 for an error. `eider-pkg vet` checks that every locked dependency has an audit record in `supply-chain/audits.toml` for its version, its content hash and the capabilities it is granted now, and says why one is not vetted; `eider-pkg vet certify <package> --who <text>` writes a record, and `[imports.<name>] path = "..."` reads the records of another project. `eider-pkg --help` lists the commands. docs/site/tooling/eider-pkg.md, "Advisories" and "Audit records".
- **`eiderc lint --deps` (#113).** The lints of a package's dependencies are reported after its own. A dependency's `[lints]` decide what is allowed in it, a `deny` there shows as a warning, and `--deny` on the command line applies to every package, so CI can refuse a dropped `Result` anywhere in the program. This completes the lint work of #113; the copy and cycle lints stay with #11.
- **A written compatibility promise, and `eiderc migrate` (#120; decision C933).** [Compatibility and migration](docs/site/tooling/compatibility.md) says what a PATCH and a MINOR upgrade may change, the rules a breaking release follows (changelog entry, compiler error with the new form, overlap where possible, the whole ecosystem built before publishing), and how editions will carry breaking changes after 1.0. `eiderc migrate <file>` prints a file with every rewrite that is safe to repeat applied (quoted imports, bare `@name(...)` attributes); `--write` rewrites a file or directory in place and `--check` lists what would change, for CI.
- **`std/iter`: lazy sequences (#109; decision C932).** `iter.range(1, n).filter(|x| x % 3 == 0).map(|x| x * x).take(3).collect()` computes only the items `take` asks for and builds one List, at the end. `Seq` is a trait with an `Item` type and `next`; the adapters (`map`, `filter`, `take`, `skip`, `take_while`, `skip_while`, `enumerate`, `zip`, `chain`) are small records that wrap their source, so a chain allocates nothing. Consumers: `collect`, `fold`, `count`, `find`, `any`, `all`, `last`, `for_each`; sources: `range`, `list`, `repeat`, `from_fn`, or `impl iter.Seq` for a type of your own; `for x in seq.each()`. Generators (`yield`) are not in this release.
- **Distinct types: `type Metres = distinct i64` (#111; decision C931).** A new type with the representation, literals and operators of an integer or float type, which mixes with nothing else: `Metres + Feet` and passing an `i64` for a `Metres` are E0401, and `as` converts. It keeps the base's `==`, ordering, hashing, copying and printing, and takes its own methods and trait impls (an impl for the base type does not apply to it). The base must be an integer or float type. Range subtypes (`distinct u16 range 1..=65535`) are not part of this release.
- **`uses R.read`: capabilities that follow an implementation (#224; decision C930).** A generic function or a trait's default method can name a bounded type parameter in its `uses`: `fn drain[R: Reader](inout r: R) uses R.read` needs what that `R`'s `read` declares, expanded per instance like `uses E`. `uses R` takes every method of the implementation, `uses Self.read` does the same in a default method. One generic function now serves a reader that needs nothing, one that needs `io` and one that also reads the clock, which before needed separate wrappers. An unbounded parameter or an unknown method name is E0203.
- **E0801 for a private type in another module's signature or field points at that declaration.** The error named the using file with the declaring file's line and column. It now shows the declaration in its own file and says which module's use needs the type to be `pub`.
- **Comptime constants hold records and lists (#228; decision C929).** `const SCHEMA: List[Table] = comptime parse(embed("schema.sql"))` is now allowed: a comptime constant may be a record, a tuple, an array, an enum value, a `String`, a `List` or a `Box` of integers, bool and text. Other comptime constants read it (`comptime SCHEMA.len()`), so a schema is parsed once at build time instead of once per constant. Each use in the program builds a new value. Floats, `Map`, functions and shared cells stay E0807. A `List[u8]` that is exactly `embed("file")` is unchanged; the six tests that expected E0807 for a record, tuple, array, Option, String or computed `List[u8]` now pass as programs.
- **Error traces: the `?`s an error passed (#108; decision C928).** When `main` returns an `Err`, the `error:` line is followed by one line per `?` the error went through, oldest first: `  passed `?` at src/config.ei:24`. The trace costs nothing until an error is returned (one call on the failing branch of a `?`), keeps the first 16 lines, and belongs to the task. A new `Err(...)` starts a new trace; an `Err(...)` written in an arm of a `match` on a Result, or in a function that takes a Result (`context`, `map_err`), passes the old error on and keeps its trace. A program whose stderr is compared byte for byte sees the new lines.
- **Property tests: `testing.property`, with shrinking (#118; decision C927).** `testing.property("name", seed, runs, |v: T| { ... })` runs the check on generated values of `T` and, when one makes it trap, searches for a smaller value that still does and prints it (`counterexample: Order(id=0, qty=-6, ...)`). `T` implements `testing.Arbitrary`: the integers, `bool`, `String`, `List`, `Option`, and records and enums with `@[derive(Arbitrary)]`. Values are built from recorded choices and shrinking edits the choices, so a generator written by hand shrinks without more code. The same seed gives the same values everywhere. docs/site/guide/testing.md, "Property tests"; test: `tests/std/property.ei`.
- **`config.load`: settings into a record (#161; decision C926).** `let s: Settings = config.load(toml, "APP", env.args())?` fills a record by reflection from the same layers as before (defaults, TOML, environment, flags). `@[config(default = "4")]` on a field is its default, `@[config(name = "http.port")]` its key when that is not the field's name. A field with no default must be set by a layer, except a `bool` (false; a bare `--verbose` sets it) and an `Option` (None). Every unset or mistyped field is a line of the error. `config.schema[T]` and `config.read[T]` are the two halves; a field type implements `config.Setting`. Test: `tests/std/config_load.ei`.
- **`pub(pkg)`: visible inside the package (#112; decision C925).** One level between private and `pub`: a `pub(pkg) fn`, `type`, `const`, `trait` or `attr` is visible to every module of its own package and to no other. From another package it is E0801, whose help says the item is `pub(pkg)`. `eider-doc` lists `pub` items only. docs/site/reference/modules.md, "`pub(pkg)`".
- **`needless_copy` comes with its fix (#113).** The finding of `eiderc lint` for `.copy()` on a value that is already a fresh copy now carries the edit that deletes `.copy()` (text and `--json`), when the source has exactly `.copy()` there.
- **`eiderc test --jobs N`: a package's test files run at once (#255).** Up to N files run at a time; each file's output is printed whole, in the order of the files, so the report is the one a run without `--jobs` gives. Each file's run has a `TMPDIR` of its own, removed afterwards, and `testing.temp_dir` now makes its directories under `$TMPDIR` (it takes `io` for that: **breaking** for a caller without `io`). A file that fails with "address already in use" under `--jobs` gets a note that it may listen on a fixed port, and the run ends with what to do about it (`testing.listen_local`, or `--jobs 1`). Six files that each wait a second took 2.4 s with `--jobs 6` and 8.4 s without.
- **Test helpers for waiting and for ports (#254).** `testing.wait_until(deadline, f)` calls `f` until it is true or the deadline passes (tried at once, then with pauses that grow from 1 ms to 50 ms), in place of a fixed sleep. `testing.listen_local(nonblock)` listens on 127.0.0.1 at a port the system chooses and returns the socket and the port; `testing.free_port()` gives such a port to a server started as another process. docs/site/guide/testing.md, "Waiting and ports", says why fixed sleeps and fixed ports fail under load. Test: `tests/std/testing_wait.ei`.
- **One command for a release: `sh scripts/ship.sh <version>` (#252).** It qualifies the commit (or accepts `target/qualification/<commit>.txt` when it says `qualified` for the same commit, siblings and toolchain), then runs `publish.sh`. A failed or incomplete qualification stops it and lists the failing or skipped checks; `--pending` publishes without one. A qualified release says `qualification = "qualified"` in `RELEASE.toml` and carries the record as `QUALIFICATION.txt` with a signature of its own. `--dry-run` and `--allow-skipped-legs` are passed on.
- **Release tests and qualification are separate runs (#256).** `scripts/verify.sh` takes `VERIFY_SCOPE`: `release` is the unit and functional tests (what `scripts/release.sh` runs, without the sanitizer builds), `qualify` the proofs and memory-safety runs, `all` both (the default). `scripts/qualify.sh` runs the qualify scope, selfhost with its leak check and the clang matrix, and writes `target/qualification/<commit>.txt` (`qualified`, `incomplete` or `failed`). `scripts/selfhost.sh` does not rerun the compiler tests when `verify.sh` passed them on the same binary for the same state. A release-scope verify takes about 21 minutes where the whole run took 38. docs/site/tooling/releases.md, "Release tests and qualification".
- **The scripts say why a result was reused or not, and what did not run (#253).** `sh scripts/verify-stamp.sh why verify | selfhost | compiler <binary>` prints one line: what was compared and the first part that differs (`not reused: clang differs: recorded ..., now ...`; a dirty tree; no record). `release.sh` and `selfhost.sh` print it before they run something again, and `verify.sh` ends with one `not run (N):` list of every skipped check with its reason.
- **A wrong `@[check(...)]` is a compile error (#172; decision C924).** `@[check(format = "emial")]` and a `min`, `max`, `format` or `one_of` on a field of the wrong kind (`@[check(min = 1)] name: String`) were reported only when the type was read. They are now E0822 where they are written, the misspelled format with its fix. The rule is general: a key of an `attr` declaration takes `@[key(values = "a, b", on = "number")]` (`values`: what a `str` key may be; `on`: `number` or `text`, the kind of field the key goes on), and `std/serialization` declares `check` with it. A field typed through an alias or a type parameter is not judged at compile time and keeps the run-time report. **Breaking** for a program that had such a rule and never read the type. Tests: `tests/checks/fail/e0822_check_*.ei`, `e0822_key_*.ei`, `e0821_key_unknown.ei`.
- **A built-in type written through a module says so (#123).** `strings.String`, `st.List[i32]` or `strings.Option[T]` was "unknown type `strings.String`" with nothing more. E0111 now adds "`String` is a built-in type, never qualified: write `String`" and a machine-applicable fix that removes the qualifier, for the integer, float and text types, `List`, `Map`, `Box`, `Task`, `Mutex`, `Chan`, `Ref`, `Option` and `Result`, through an import alias too. Test: `tests/checks/fail/e0111_qualified_builtin.ei`.
- **`@[track_caller]`; `testing.assert_eq` names the caller's line (#72).** A function declared `@[track_caller]` reports the line of its call in its `panic` and `assert`, so an assertion helper points at the test that used it. `testing.assert_eq`, `assert_ne` and `assert_ok` are declared with it: a failure used to name a line of std/testing.ei. docs/site/reference/attributes.md, "The built-in attributes".

## 0.8.2

A patch release. **Fixed: a WebAssembly module that unwraps an `Err` whose message is built at run time failed to load** (a `LinkError` on `env.ei_trap_owned`; present since 0.7.7, when the LLVM backend began to emit that call). `core/wasm/eider_rt.c` now defines `ei_trap_owned`, which reports the message like `ei_trap` and frees it. Test: `tests/wasm` (`must_be_positive`, loads and traps). The documentation of the guides, reference, tooling pages and README is brought up to 0.8.1 (back end, platforms, getting started, removed "not yet" claims), and decision C922 records the `serialization` rename. No change to the language or the compiler's output apart from the version.

## 0.8.1

The rest of the memory-safety plan for 0.8 (#246): **two soundness bugs fixed** (a program the checker accepted used memory after it was freed), the claim written down, and the FFI boundary specified. A patch release, except for the rename below.

**Breaking, by decision (#207): `std/serial` is `std/serialization` and the attribute `@[serial(...)]` is `@[serialization(...)]`.** The old names are removed outright, with no alias: change `import std.serial` to `import std.serialization`, `serial.Serialize` and the rest to `serialization.*`, and `@[serial(...)]` to `@[serialization(...)]`. `@[derive(Serialize, Deserialize)]`, `@[json(...)]` and `@[toml(...)]` keep their names. Every library and tool that used the old names (eider-json, toml, openapi, postgres, sql, rpc, proto, http, analyzer, the example service) is migrated and has a new patch version.

- **Fixed (soundness): `List.swap` was not a write (#250, CB1).** A pointer reference into a shared List was not refreshed after `swap`, so a later read could use freed memory. `swap` is now a write (`W_SWAP`) that refreshes the references it invalidates. Test: `tests/safety/run/s9_swap_shared_list.ei`.
- **Fixed (soundness): an earlier read in a call was not protected from a later `inout` argument (#251, CB2).** In `f(a[0], inout a)` the first argument could be read after the second freed or moved its buffer. A read of a heap-owning place that a later argument may write is now a snapshot. Test: `tests/safety/run/s9_earlier_read_later_inout.ei`.
- **The reference and aliasing rules are written down (#187, #188).** `docs/design/language-semantics.md` (what ownership, references, `inout`, closures and drops mean) and `docs/design/soundness-argument.md` (five invariants and the argument they suffice; it found the two bugs above). Neither has been reviewed by anyone outside the project.
- **The list of thread crossing points is checked by machine (#189).** `tests/safety/crossing.sh` fails when a builtin is not classified as crossing or not, when a crossing point does not apply the uniqueness glue, or when a new thread start appears.
- **Policy (#195).** `SECURITY.md`, the soundness policy with a table of past soundness bugs, and `docs/design/audit-brief.md` for an external reviewer.
- **Soundness evidence: more of the C core is model-checked (#190).** `tests/cbmc/` adds the channel ring (`chan_queue.c`: FIFO order, bounds, growth), integer and quoted-string output (`fmt.c`), the wait queue and `task_unpark` (`wait_queue.c`), and `arg`, `out_*` and `spawn_env` (`core_proc.c`), each with mutants that must fail; the bounds are small (the docs give them). CBMC found no bug. Not covered: `fmt_int`/`fmt_pad`, `wait_unlink`/`wait_complete`, the run queue and steal (too large for the memory available), and the parkers (threads; TSan covers them).
- **The trusted base (#190, #194).** `docs/design/trusted-base.md`: the third-party code, the interpreter-as-checker evaluation, and a measured comparison of a helper process and WebAssembly for isolating C.
- **FFI (#192, #193).** `docs/site/reference/unsafe-contract.md` states what `unsafe` and `ffi` code promise. An `[ffi]` table in `eider.toml` (`symbols`, `libs`) limits what a package binds: E0814, and the `undeclared_ffi` lint (a warning) for a package with externs and no table. `std/fd.Owned` is a file descriptor that closes on drop; `fs.read_range` uses it.

## 0.8.0

The first step of the memory-safety plan for 0.8 (#246): more of the C core and the compile-time interpreter checked by machine, and std functions that only read text taking a `String` too. **A minor release: every library and tool moves to the 0.8 series, and a package that says `eider = "0.7"` is refused (E0811).**

- **std functions that only read text accept a `str` or a `String` (#218; decision of 0.7.7).** `config.Config`'s `default`, `env`, `has`, `source`, `str`, `int`, `bool` and `duration_ms`, `fmt.grouped`, and `validate.known` and `validate.valid` take `T: strings.Text`. Every call that passed a `str` still compiles. `Failure.new` and `context` (std/error) keep their `str`: `std/strings` imports `std/error`. Tests: `tests/std/config.ei`, `tests/std/fmt.ei`.
- **Soundness evidence: the reactor's timer heap is model-checked (#190).** `tests/cbmc/timer_heap.c` runs `heap_push` and `heap_remove` of `core/eider_rt.c` under CBMC for every order of deadlines (ties included) of up to 4 waits: min-heap order, each wait's `hidx` its slot (or -1 once removed), `hn` the live count, `next_dl` the earliest. A heap without the sift-down in `heap_remove` fails it. The release gate's `cbmc` leg runs it.
- **Soundness evidence: the compile-time interpreter is compared with compiled code on closures and traits (#191).** `tests/safety/diff/gen3.ei` writes programs with closures that capture a scalar, a List, a String or a record (a later write to the original must not show: capture is a snapshot), nested closures, closures passed to a higher-order function, stored in a list or returned from a function, and generic calls bounded by a trait with a default method that one implementor overrides. The interpreter and the compiled code agreed on every program (40 programs of 60 functions). Threads are not covered.
- **Issues that were fixed earlier and are closed with this release:** #183 (a scalar `let` copies; a write under a live reference is E0308) and #198 (scalar place arguments are two-phase), both in 0.7.7; #234 (the `{{` escape, 0.7.7).
- **Not in this release (0.9 or later):** the external audit (#188, #195), the proof that the checker implements the model, CBMC of the parkers and the process code, and the FFI work (#192, #193, #194). Renaming `std/serial` (#207) stays parked.

## 0.7.11

Recursive records derive for every format (#249).

- **`Serialize`, `Deserialize`, `Counted` and `Checkable` for `Box[T]` (#249; decision C919).** A `Box[T]` is written as its contents in every format and read as a `T` that is boxed, so `Option[Box[Node]]` is a node or null and a record that holds itself (`type Node = { value: i64, next: Option[Box[Node]] }`, the only way to write one, E0108) derives `Serialize` and `Deserialize` like any other, as do `List[Box[Tree]]` children. An absent member of an `Option[Box[T]]` is `None` and a required `Box[T]` is `missing field`, as for `T`; an error names the path through the boxes (`next.value: ...`); `@[check(...)]` (`min`, `max`, `min_len`, `max_len`, `format`, ...) applies to what the box holds. Test: `tests/std/serial_box.ei` (a linked list, a tree, transparency, absent members, error paths, checks, a 2,000-level chain). docs/site/guide/json.md has a "Recursive types" section.
- **`serial.from_value` limits the nesting of its input; `serial.from_value_with` sets the limit (#249; decision C919).** A recursive type makes the depth of a value unbounded by its type, and a reader keeps the path of every level it is inside, so the memory of reading a `serial.Value` grew with the square of its depth (20,000 levels took about 1 GB; construction and `to_value` are linear). `from_value` now returns an error, before it reads anything, for a `Value` with lists or maps nested more than `serial.MAX_DEPTH` (512, the depth eider-json's `parse` accepts) levels deep: `nesting is deeper than 512 levels (`serial.from_value_with` sets the limit)`. `serial.from_value_with[T](v, max_depth)` takes a limit of your own. **A `Value` nested deeper than 512 that `from_value` read before is now an error: read it with `from_value_with`.** The check stops at the limit, so a value of any depth needs only that much stack. A document read from outside was already bounded by its parser (eider-json's `from_json` stops at depth 64, `parse` at 512). A depth counter inside the `Serializer` and `Deserializer` traits (for the format readers) would change what format implementors write, so it is left for 0.8.

## 0.7.10

A checker crash fixed, wrapping arithmetic as methods, and a clearer error for copying a record that holds a `sync.Lock`.

- **Fixed: `eiderc` crashed on a `break` or `continue` after a closure that holds a closure, inside a loop (#248).** `eiderc check` stopped with `runtime error: integer overflow in - (eiderc/check.ei)` instead of compiling. A closure body resets the loop count and loop frames but not the loop labels, and each closure exit trimmed the labels to the frames, so an inner closure removed the enclosing loop's label and the next `break` indexed an empty list. A labeled `break` inside a closure in a labeled loop indexed the loop frames with a label's position, the same defect hidden. The labels are now saved and reset with the frames. Test: `tests/run/loop_exit_nested_closure.ei`.
- **`wrapping_add`, `wrapping_sub`, `wrapping_mul` and `wrapping_neg` (#220).** `import std.checked` adds them to `i16`, `i32`, `i64`, `u8`, `u16`, `u32`, `u64` and `usize`, next to the `checked_*` family: the methods for the `+%`, `-%` and `*%` operators (the result modulo 2^bits), for a generator or hash that overflows on purpose. Test: `tests/std/checked.ei`.
- **Copying a record that holds a `sync.Lock` stays an error, and the error says what to do (#214; decision C918).** The help of E0601 for a record that holds a `Chan` (a `sync.Lock` is one) now says to build the record again from its parts, which shares the handle on purpose, and docs/site/reference/concurrency.md shows the builder. `.copy()` never shares, and a copy that forked a Lock would silently split state such as eider-http's `Metrics`. Test: `compiler/tests/check/fail/e0601_copy_lock_in_record.ei`.
- #238 (`unwrap` and `expect` say what the error was), #211 (a Lock is poisoned by a contained trap) and #219 (disjoint fields of one record are borrowed together) were fixed in 0.7.7; their issues stayed open and are closed with this release.

## 0.7.9

The fix for a crash of programs that start and end many tasks (a use-after-free of task stacks, present since 0.7.7 and made likely by 0.7.8, which is therefore a pre-release), and memory safety (#246): Eider states what a program without `unsafe` or `ffi` cannot do, checks it more, and requires the checks of every release.

- **Fixed: a finished task's stack was cached before its pages were discarded.** `stack_put` published the stack in the cache and only then called `madvise(MADV_DONTNEED)` on everything below its top 16 KiB. In between, another worker could take the stack for a new task, and the discard then zeroed that task's live frames: a wait record read back as zeros, return addresses of 0, garbage frames. Programs that start and end many tasks crashed (SIGSEGV, exit 139) intermittently, more often unoptimized (bigger frames reach below the top 16 KiB). The pages are now discarded before the stack is published. Measured on eider-http's `tests/server_test.ei` in a Fedora 44 VM: unoptimized 5 of 20 runs crashed on 0.7.7 and 14 of 20 on 0.7.8, optimized 0 of 20 and 4 of 20; with the fix 0 of 40 and 0 of 40, and the TSan legs and eider-http's suite are green. The bug is in 0.7.7 too; 0.7.8's faster task turnover made it far likelier, and 0.7.8 was marked a pre-release. core/eider_rt.c `stack_put`. PROPOSED_RELEASE.md has the evidence. Test: `tests/core/task_test.c` `test_stack_reuse`, run by the `task hooks` configuration of `tests/core/run.sh` (a test-only hook, compiled out of normal builds, widens the window; with the old ordering it crashes every time).
- **Fixed: `net.lookup` could fail with `cannot resolve localhost: Resource temporarily unavailable` on a busy machine** (present since the resolver thread of 0.7.x; found while verifying this release: it made unrelated tests fail intermittently, and it explains an old `os_test` flake). The lookup's thread writes its "done" byte to a pipe and only then publishes its state; `ec_dns_finish`, woken by the byte, gave up after 2000 `sched_yield`s and returned `-EAGAIN` if the thread had been descheduled in between. It now waits (at most 2 s) when the byte is there, and still returns `-EAGAIN` at once for a lookup that is genuinely running. Test: `tests/core/os_test.c`, run with a test-only hook (`-DEI_CORE_TEST_HOOKS`, the `core dns-hook` configuration of `tests/core/run.sh`) that holds the thread 30 ms between the byte and the state: the old logic fails it, the fix passes.
- **The claim, its rules and a soundness policy** (docs/design/memory-safety.md, soundness-policy.md): rules S1 to S13, each tied to the code that enforces it and its tests; `tests/safety/` holds programs that must be rejected, programs that must be accepted and run-time behaviour, and a leg fails when a rule has no tests.
- **Machine-checked parts:** Lean 4 proofs of the safety model (`proofs/`, five stages, 115 theorems, no `sorry`: value semantics with a checked index; copy-on-write refines value semantics; the protection rule; aliases and `inout` exclusivity; thread crossing keeps buffer graphs disjoint) and CBMC harnesses for the C core's buffer and String functions (`tests/cbmc/`).
- **Every release requires them** (docs/site/tooling/releases.md): `verify.sh` has a `memsafe` leg (proofs, CBMC) and runs 1,000 sanitizer-fuzz mutants (accepted programs built and run under ASan+UBSan with the C-core invariant checks); `RELEASE.toml` records `memory_safety`. The release environment is `scripts/release-env/` (a Containerfile and a hatchd recipe, with Lean and CBMC).
- **Fuzzing and differential checks:** `SAN=1 scripts/fuzz-check.sh` (60,000 mutants run once, no report); `tests/safety/diff` compares the compile-time interpreter with compiled code on generated integer and heap-value programs.
- **C core:** invariants I1 to I6 asserted under `-DEI_RT_CHECK_INVARIANTS`, a hardened build configuration in `tests/core/run.sh`, and the audit in docs/design/c-core-audit.md.
- **FFI buffer guard** (memory safety, #246): for an `inout List[u8]` passed to an `extern "c"` function declared outside `core` and `std`, the buffer gets 64 spare bytes with a canary pattern after it, checked when the call returns; a C function that wrote past the end traps, naming the function and the line, instead of corrupting the heap. Core's own externs are not guarded (their buffers have no spare room by design). Limits: a read overrun, a store that skips the canary or lands past 64 bytes is not seen. Test: tests/safety/ffi.
- **Soundness** (docs/design/soundness-policy.md, S0): before 0.7.9 a task that waited (sleep, descriptor or parker wait, channel receive, join) while holding a `Mutex` trapped only after it had registered its wait; if that trap was contained (`Task.catch`) the reactor, a channel queue or a joiner list kept a pointer into the abandoned stack frame and later wrote through it or woke a freed task. Present since the lightweight tasks were added (the first version that has it was not determined); fixed as described in the next item. Test: `tests/safety/run/s11_wait_holding_mutex.ei`.
- **Reactor and scheduler fixes from the R3 audit of #246:** a task that waits while holding a `Mutex` now traps *before* it registers its wait (the trap used to leave a dangling wait record in the reactor, a channel queue or a joiner list: memory unsafety in safe code), also when the wait would have completed at once; a lost poller hand-over that could stall timers and descriptors; `fd.wait_ready` of a descriptor beyond the process limit is `-EBADF` instead of a huge allocation; a timeout near `INT64_MAX` no longer overflows the thread-path deadline; a forged atomic-cell handle with an even generation is rejected (it could alias two cells).
- **Soundness-adjacent fixes in the C core** (found by the audit of #246, docs/design/c-core-audit.md): `ec_spawn_ex` and `ec_run_ex` computed `argc + envc` in a signed `int` (undefined behaviour for counts near 2^31; now refused above 100,000,000), and a child that could not lift its report descriptor was reported as a successful start (it now reports the failed step).

## 0.7.8

Throughput of task-based servers (eider-http against axum, same machine: 33% to about parity; eider-http's CHANGELOG has the numbers).

- **Scheduler: a worker polls its own reactor shard.** There is one reactor shard per worker (up to 64; it was up to 8, by descriptor number), a task's descriptor and timer waits go on the shard of the worker it runs on, and a worker whose queue is empty polls that shard without waiting before it steals or sleeps. A task woken by its own worker's poll runs there, so a loaded server's connection tasks stay on their workers and no longer cost a futex wake-up and a hand-off each (about 22 futex calls per request down to under 1). The poller and the monitor still poll every shard. No API change; waits, timers, parkers, cancellation and the task dump behave as before. core/RUNTIME.md.
- **`EIDER_WORKERS` defaults to the CPUs the process may run on** (its affinity mask: `taskset`, a container's cpuset) instead of the machine's; at least 4 and at most 64 as before. A process not restricted to some of the CPUs sees no change. Setting `EIDER_WORKERS` still wins. (A cgroup CPU quota is not an affinity mask and is not counted.)
- **`sys.lit` and `std/bytes` are native bulk operations.** `sys.lit` is `s.bytes()` (it pushed one byte per FFI call), `bytes.slice`, `append`, `concat` and `split` use `List.slice` and `List.extend`. Same results (tests/std/bytes_ops.ei, checked against 0.7.6's); every program that builds byte strings is faster.
- **`fd.wait_ready_or_unpark(fd, interest, parker, dl)`** (new): a descriptor, a `sync.Parker`'s unpark (a permit left before is taken) or a deadline; `Woke` is `FdReady | Unparked | DeadlinePassed`. One registration with the poller in a task. For a task that waits on a socket and on a signal from other threads without a descriptor for the signal.
- **`net.try_send(sock, data)`** (new): `send` on a non-blocking socket, `None` when the send buffer is full.
- **`publish.sh` and `release.sh` take `--allow-skipped-legs`** (the owner's decision, for a machine that cannot run a verify leg: a TSan that cannot follow `longjmp`, the other clang versions): the release goes ahead and says which legs were skipped, in RELEASE.toml (`skipped_legs`) and in the release notes. Without it a skipped leg still stops a release. docs/site/tooling/releases.md.
- Tests: tests/std/fd_unpark.ei (a thread and a task), net_try_send.ei, bytes_ops.ei.

## 0.7.7

**The release key changed** (decision C914): releases from 0.7.7 are signed with key `E679042E15631DD2`; the first key's secret half
was lost. An `eider` older than 0.7.7 rejects them: reinstall once with `install.sh` (`eider self update` cannot).

A patch of correctness fixes in the checker and the runtime, three of them breaking, and the std, tooling and test-runner work for hatchd (the Firecracker manager, the first systems program written in Eider): see "Std, tooling and runner" below. The fixes: a `let` of a scalar now copies
(#183), a write under a live reference is E0308, and a `sync.Lock` is poisoned by a contained trap instead of
deadlocking (#211; `Lock.reset` recovers). Disjoint fields of one record can be borrowed together (#219) and scalar
places are two-phase arguments (#198). eider-analyzer moves to 0.7.4 (a fixture); the other libraries needed no change
and stay where they are. `eiderc audit-refs` is removed.

### Std, tooling and runner

Additive, except where marked. Things a program might notice: `fd.Stat` has a new last field and the core's stat record is
40 bytes; the std functions listed under #218 gained a type parameter; `Result` and `Option` have an `expect` method; a call
`skip(reason)` is the test runner's unless the program has its own `skip`; the E0807 message for a bad `comptime` constant type and
the E0001 text for a non-expression `{...}` in a literal were reworded (the codes are unchanged).

- **Text arguments take a `str` or a `String` (#218).** A `String` still can't be passed where a `str` is expected (a `str` taken
  from it could outlive it), and there is no `as_str`; instead the std functions that only read a text argument are generic
  over `strings.Text`: `stream.error`, `os_error`, `timed_out`, `write_str`, `reader_str`, `serial.error`, `fail`, `expected`,
  `member`, `testing.suite`, `table`, `bench`, `fuzz`, `temp_dir`. Existing calls with a `str` compile as before (these
  functions gained a type parameter, so a call that wrote the type arguments out would need the new one). Decision C913.
- **`unwrap` and `expect` say what the error was (#238).** `r.unwrap()` on an `Err` now traps with `called `unwrap` on an Err
  value: <the error>` (when the error type has Show: every `String` error from std, every derived record or enum), and
  `expect(msg)` (new on `Result` and `Option`) with `msg: <the error>`. An error type that cannot be shown still unwraps, with
  the message alone. docs/compiler.md "C8.93", decision C910.
- **Tests: failed asserts clean up, `skip(reason)`, `--strict`, `eiderc test <dir>` (#240, #241, #244).** An `assert` that
  fails directly in a `test` block's body now runs the test's `defer`s and drops before the failure ends the test (in a function
  the test calls it is still a trap); `skip(reason)` ends a test as skipped, reported and counted apart (`7 tests, 0 failed, 2
  skipped`) and a failure with `--strict` or `EIDER_TEST_STRICT=1`; `eiderc test` runs a package's tests (it already did, with
  no file) and now also `eiderc test <dir>`, aggregating skips. A program's own `skip` function or variable is unaffected.
  Diagnostics: E0401 for an array where a `List` is expected suggests `List[...]` (#225), E0001 for a non-expression `{...}` in
  a literal names the `{{` / `}}` escape (#234). docs/compiler.md "C8.94", decision C911.
- **`serial(skip_none)` (#242).** `@[serial(skip_none)] initrd: Option[String]` (also `json`, `toml`) leaves a `None` field out
  when writing instead of writing a null. docs/compiler.md "C8.95", decision C912.
- **`proc.run_spec`: stdin, environment, directory (#239).** `proc.run_spec(argv, proc.captured(), proc.spec().with_stdin(bytes)
  .with_env(n, v).with_cwd(dir))` runs a program with input fed while its output is collected (large input and output do not
  deadlock; the deadline covers the feeding), an added or replaced environment, a directory and optionally a new session. New
  core call `ec_run_ex`; `ec_run` and `proc.run_with` behave as before. docs/compiler.md "C8.92", decision C909.
- **`std/fs`: `stat`, `lstat`, `read_range`, `statvfs`; the allocated size (#212, #233).** `fs.stat(path)` and `fs.lstat(path)` return
  a `fd.Stat`, which has a new last field `allocated` (bytes on disk: below `size` for a sparse file) and the kinds
  `fd.CHAR_DEVICE` and `fd.BLOCK_DEVICE`; `fs.read_range(path, offset, max)` reads part of a file; `fs.statvfs(path)` gives the
  file system's block size, total, free and available bytes and inodes. The core's stat record is 40 bytes now and `ec_statvfs`
  is new (core/ABI.md). Code that only reads `fd.Stat` fields is unaffected. docs/compiler.md "C8.91", decision C908.
- **`child.start_with`: files, environment, directory, new session; process groups (#239, #233).** `child.start_with(argv,
  child.options().with_stdout(child.Append(log)).with_stderr(child.Stdout).with_env(..).with_cwd(..).detached())` starts a
  program with a stream sent to a file (read, create-and-truncate, append), to a descriptor of ours, or stderr to stdout, with
  the environment added to or replaced, a working directory and a new session or process group, no shell in between; an
  `Err` names the step that failed. `child.kill_group`, `wait_group`, `setsid`, `set_group` and `group_of` are the process
  group calls. New core calls `ec_spawn_ex`, `ec_setsid`, `ec_setpgid`, `ec_getpgid` (core/ABI.md); `ec_spawn` and
  `child.start` behave as before. docs/compiler.md "C8.90", decision C907.
- **`std/fs`: advisory locks, `chmod`, and a mode on write (#243).** `fs.lock(path, exclusive)`, `fs.try_lock` and
  `fs.lock_until(path, exclusive, deadline)` return a `Lock` that is released when it is dropped, so it works with early
  returns and `?` (a missing lock file is created, a directory can be locked, children do not inherit it). `fs.chmod(path,
  mode)`, `fs.write_mode(path, data, mode)` and `fs.append_mode` set or create with permission bits in one step (modes above
  `0o7777` are errors). New C core calls `ec_chmod` and `ec_write_file_mode` (core/ABI.md) and `os.fd_release`; `fs.write` and
  `fs.append` are unchanged. docs/compiler.md "C8.89", decision C906.
- **`comptime embed_dir` and std/embed (#229).** `const WEB: List[u8] = comptime embed_dir("web")` embeds every file under a
  directory (recursively, sorted by path, confined to the package like `embed`; a symbolic link to a directory is an error) as
  one archive, and the new `std/embed` reads it with no capability and no file system: `embed.get(web, path)`,
  `embed.paths`, `embed.assets` (`Asset = { path, data }`), `embed.count`. Take the constant once into a `let`: each use is a
  copy of the archive. docs/compiler.md "C8.88", decision C905.
- **`comptime embed` of binary files (#160, #102).** `const LOGO: List[u8] = comptime embed("web/logo.png")` is the file's
  bytes, any content (NUL included); the constant's type picks the form of the one `embed` (`str` still needs valid
  UTF-8, and says to declare `List[u8]` when it is not). The file is private data in the binary, a use makes a new list
  of it (one allocation and copy), and a constant of this kind is exempt from E0504 (it owns no heap memory). The path
  rules and the build-time errors (E0807: missing file, outside the package, a directory, an argument that is not a
  literal, an initializer that is not the `embed` call) are the text form's. The comptime constants of other types are
  as before; nothing existing changes. docs/compiler.md "C8.87", decision C904.
- **`build --target <triple>`: static musl executables (#226).** `eiderc build app.ei --target x86_64-linux-musl`
  (or `aarch64-linux-musl`) passes the target, `-static` and `-fuse-ld=lld` to the clang that builds the IR and the C
  runtime (`$CC`, else `clang`) and `--sysroot=$EIDER_SYSROOT` when set. It adds no tool: the build host needs clang,
  lld and the target's musl headers and static libraries (docs/site/tooling/cross.md). Verified: a program using
  threads, a TCP connection, a file and a child process builds on x86-64 into an executable with no interpreter and no
  `NEEDED` entries (`tests/cross`, in `verify.sh`; skipped without `$EIDER_SYSROOT`). aarch64 compiles and links up to
  the target's compiler-rt builtins, which a plain clang does not have, and has not been run; its tasks are OS threads
  on musl. Programs importing `core/crypto` still link the host's backend. Nothing changes without `--target`.

The checker's rules for names, borrows and arguments, three of them breaking (fix forward, no shim; the
repository and the fourteen libraries were migrated).

- **A `let` of a scalar copies; no write under a live reference (#183; decision C900).** `let start = i; i += 1`
  silently changed `start` because a `let` of a place is a reference. Now a `let` or `let mut` of a place of a
  scalar type (an integer, a float, a `bool`, a `str`, `()` or an enum without payloads) takes a copy, as do the
  read-only bindings of a pattern of a place; `let mut left = c.bits` of a read-only `c` is no longer E0307. For
  every other type the `let` still names the place, and a write to an overlapping place (an assignment, a
  resizing method, an `inout` argument, `inout self`; two indices count as equal) while the reference is used later
  is **E0308** "can't assign to `p.name` while `n` refers to `p.name` (bound on line 5)", with the fix `.copy()` at
  the binding. Code that relied on a reference seeing a write (`let o = orders[0]; orders[0].qty = 5; print(o.qty)`
  now binds `o.qty` first or copies) must say so; `mut` pattern bindings and `let mut` of a non-scalar place are
  still mutable aliases. `eiderc audit-refs` is removed: the checker reports every site it listed. The change fixed
  a bug of the compiler itself: `let in_ret = p.in_ret; p.in_ret = false` in the parser was always `false`, so
  `fn make() -> fn() uses io` gave the *type* the capability instead of the function (against C642 and
  docs/site/reference/grammar.md); it now declares a function that uses `io`, and a result type with capabilities is
  written in parentheses or through an alias (tests/checks/fail/e0401_fn_caps_mismatch.ei).
- **Disjoint fields are borrowed together (#219; decision C901).** E0301 compares variables and the fields below
  them: `s.d.feed(inout s.pending)`, `f(inout a.b.x, inout a.c)` and the same through `self` compile. Overlapping
  paths (`s` and `s.d`, `s.d` and `s.d.tags`), two elements of one list and a reference (which counts as its whole
  variable) are still E0301, and a read-only receiver that is a place now counts as a read (`s.d.peek(inout s.d)`
  was accepted). The messages name the places (`s.d.tags` overlaps `s.d`).
- **Scalar places are two-phase arguments (#198; decision C902).** A place of a scalar type read beside an `inout`
  borrow of the same variable is a copy made before the access begins: `p.add(p.x)`, `bump(inout s, s.k)`,
  `both(inout x, x)` and `f(x, inout x)` compile. A String, List, record, tuple or array place is passed as a
  reference and stays E0301 (`.copy()` it first). Together with calls (0.7.0) and operators (0.7.1) that is the
  sound part of two-phase borrows; a full reservation rule would pass references the callee could see change.
- Tests and docs: compiler/tests/run/scalar_copy.ei, `e0308_sees_*`, `e0301_*` field cases and
  `pass_two_phase_and_fields`; docs/site/reference/memory.md (bindings, exclusivity, the protection rule),
  errors.md (E0301, E0307, E0308), docs/compiler.md "C8.6". The tests that exercised "a reference sees writes"
  (compiler/tests/run/refs.ei, tests/run/ref_pointer.ei, tests/bench/refs.ei) and seventeen E0301/E0307/E0308 compile-fail
  cases that used a number now use a String or a Drop record. eider-analyzer: its codes fixture follows.

- **A `sync.Lock` is poisoned by a contained trap in its closure, not left empty (#211; decision C903).** A trap contained with `Task.catch` (also a pool job, `spawn_caught`, a group child) while `modify`, `with` or `update` held the value used to leave the Lock empty, and every later `get`/`modify` blocked for ever. Now the runtime puts a poison marker into it: waiters already blocked wake, and every later use traps at once with `sync.Lock is poisoned ...`; `Lock.poisoned()` asks and `Lock.reset(v)` makes it usable again. The value that was taken out is not restored (the closure changed it in place). The runtime gains `ei_guard_enter`/`ei_guard_leave` (core/RUNTIME.md "Lock-like channels"), bound in core/os.ei with only `ffi`.

## 0.7.6

A patch that unblocks the network libraries. The crypto package ships in the toolchain (`[deps.crypto] toolchain = true`),
so eider-tls, eider-postgres and eider-sql build and are consumed with an installed toolchain and no checkout; the crypto
package gains RSA (PKCS#1 v1.5 and PSS), ECDSA and ECDH on P-384 and ECDSA with SHA-384/512, so 117 of the 121 roots of the
system CA bundle now verify; eider-tls speaks the new schemes; and eider-http serves and fetches https and wss through a
`Transport` layer (eider-http 0.7.4). Libraries: eider-tls 0.7.2, eider-postgres 0.7.2, eider-sql 0.7.2, eider-http 0.7.4.
The aarch64 crypto backend is cross-built only; it has not been run on ARM hardware.

- **The crypto package ships in the toolchain (#222; decision C898).** A toolchain archive now holds `packages/crypto` and
  `lib/crypto/awslc-noasm/` (AWS-LC's portable build for its target, `libeider_crypto.a`, 3.4 MB), and a manifest says
  `[deps.crypto]` with `toolchain = true` (`eider-pkg add crypto --toolchain`) to use it, with `uses` granted like for any
  dependency. eider-pkg resolves it under the toolchain's root, eider.lock records it as `toolchain+packages/crypto`,
  and a git package may have one, which a path dependency forbids: eider-tls, eider-postgres and eider-sql no longer need
  an eider-lang checkout (their `scripts/env.sh` links and the README caveats are gone; each has an Unreleased entry).
  A program that imports crypto links the backend the toolchain ships when it has no `scripts/crypto-build.sh`
  (`awslc` and `awslc-noasm` name it; `openssl`, `libressl`, `awslc-aead` and the sanitizer build need a checkout).
  `scripts/release.sh` builds a project with a toolchain dependency on crypto with each unpacked archive and checks
  the archive's machine; `tests/pkg/toolchain.sh` does it against a toolchain layout without `scripts/`. The
  aarch64 archive's backend is cross-built and, like the rest of that archive, not run.

- **crypto: RSA, ECDSA P-384 and ECDSA with SHA-384/512 (#221; decision C899).** `packages/crypto` gains RSASSA-PKCS1-v1_5
  and RSASSA-PSS verification and signing with SHA-256/384/512 (`rsa_pkcs1_verify`, `rsa_pss_verify` with an exact salt
  length, `rsa_pss_verify_tls` with the hash length, `rsa_pkcs1_sign`, `rsa_pss_sign`, `rsa_pss_sign_tls`), RSA keys from
  SubjectPublicKeyInfo, PKCS#8, PKCS#1 or (n, e) (`public_key_from_spki`, `private_key_from_der`, `rsa_public_from_ne`,
  `rsa_private_from_der`; moduli of 2048 to 8192 bits, odd exponents 3 <= e < 2^33, the same on every backend), ECDSA and
  ECDH on P-256 and P-384 with any of SHA-256/384/512 (`ec_secret`, `ec_public`, `ec_sign`, `ec_verify`, `ec_agree`,
  DER and r || s forms), and `supports` for each. RSA key generation and encryption are not offered. The core's ABI
  gets `ec_crypto_ec_*`, `ec_crypto_rsa_*`, `ec_crypto_spki_parse` and `ec_crypto_priv_parse` (core/ABI.md, core/crypto/README.md);
  it is the same glue file against the OpenSSL API, so AWS-LC, OpenSSL 3 and LibreSSL provide all of it. Tests on every
  backend: Wycheproof RSA PKCS#1 (8 files) and PSS (8), ECDSA P-384 (3), ECDH P-384; NIST CAVP RSA SigVer, ECDSA P-384
  and P-256 with SHA-384/512, ECDH P-384; keys and signatures made by the system openssl, and a differential test in both
  directions against the `openssl` command (10 987 Wycheproof and 1 781 CAVP checks pass on each backend).

## 0.7.5

A patch with one breaking change: `var` is removed from the language. eider-analyzer moves to 0.7.3, tree-sitter-eider
to 0.7.2, and the libraries that used `var` (eider-http 0.7.3, eider-tls 0.7.1, eider-postgres 0.7.1, eider-sql 0.7.1)
are migrated; the other libraries did not use it. Code for 0.7.5 that still says `var` fails with E0001, and the help
shows the `let mut` replacement; mind that `let mut x = place` is an alias, where `var` made a copy.

- **`var` is removed (#2; decision C897).** Fix forward, no warning stage and no shim: a statement that starts with `var`
  is the syntax error E0001 "`var` was removed: write `let mut`", whose help shows the replacements (`let mut x = e`, `let mut
  x = e.copy()` for a copy of a place, `let (mut a, mut b) = e`); there is no machine-applicable fix, because
  `let mut x = place` is an alias, not the copy `var` made. `var` is no longer a keyword (30 keywords; it is an ordinary name
  now), `eiderc migrate-var` and `scripts/migrate-var.sh` are gone (eiderc 0.7.4 and earlier still rewrite old code). The
  repository is migrated: compiler/, std/, core/, packages/, tests/, examples/, the docs' code blocks and the library
  repositories (eider-http, eider-tls); std's last `var` (std/sort) is a List built by pushing, with no `Copy` bound added.
  eider-analyzer and tree-sitter-eider drop `var` from their keyword lists and the lexicon.

## 0.7.4

A patch: two new libraries for databases, eider-postgres (`postgres`, a PostgreSQL client with a pool, typed queries
and TLS through eider-tls) and eider-sql (`sql`, migrations, a database-free SQL checker, `eider-sql gen` for typed
code, a safe query builder). Both are new repositories at 0.7.0. Nothing in the language or std changes.
Both depend on eider-tls and the crypto package by path until the crypto package is shipped (see the issues on it).

- New library eider-postgres (#36): a PostgreSQL client in Eider (`postgres`), protocol v3 over std/net. Cleartext,
  MD5 and SCRAM-SHA-256 authentication, simple and extended queries with a prepared-statement cache, text and binary
  results, typed errors with every field, transactions and savepoints (`transaction` rolls back on Err or trap), COPY,
  cancellation and deadlines, LISTEN/NOTIFY, a bounded connection pool, typed queries from records through
  std/serial, and TLS through eider-tls in `postgres.secure`. Tested against PostgreSQL 16, 17 and 18 in a podman
  container (skipped without podman). Registered with the other libraries in the release scripts (version.sh,
  check-tools.sh, verify-stamp.sh) and LAYERS.md.
- New library eider-sql (#104): checked SQL on eider-postgres (`sql`). A SQL checker with no database (lexer, DDL
  reader, SELECT/INSERT/UPDATE/DELETE checker that infers parameter types and result columns; `unsupported:` for CTEs,
  subqueries and the like; agrees with PostgreSQL's Describe on a 165-query corpus), usable at compile time through
  `embed` and `comptime` (a bad query fails the build), the `eider-sql check|gen|schema|migrate|status` program (typed
  Eider modules from annotated `.sql` files, the sqlc design), forward-only checksummed migrations under an advisory
  lock, transaction helpers, `load_many`, and a typed injection-safe builder. Registered with the other libraries.

## 0.7.3

A patch that reshapes the library layer: logging and the command line leave std for libraries of their own, and
compression and TLS 1.3 arrive as libraries. Four new repositories, all at 0.7.0: eider-logging
(`logging`), eider-command (`command`), eider-compression (`compression`), eider-tls (`tls`). eider-http moves to 0.7.2
(logging, `Content-Encoding`), eider-analyzer to 0.7.2 (its std module list), the shopping example to 0.7.1. Breaking
before 1.0, with no shim: `import std.log` is `import logging`, `import std.cli` is `import command`, and the
attribute `@[cli(...)]` is `@[command(...)]`. Not in this release: eider-http over TLS (needs the crypto package
shipped; see the issues on it) and RSA in the crypto package.

- **`std/log` and `std/cli` are libraries now (#216, #217, #213; decision C896).** Fix forward, no shim: `std/log.ei`, `std/cli.ei` and their tests are removed from std. The code lives on in two new repositories, **eider-logging** (package `logging`: `import logging`, `logging.new(logging.Info)`; adds the level `Off`, a memory sink for tests and `Logger.with_context` for trace ids) and **eider-command** (package `command`: `import command`, `command.parse`; adds bash, zsh and fish completion scripts and `tool help <command>`). To migrate: a `[deps.logging]` / `[deps.command]` table in `eider.toml` (repositories klxdev/eider-logging and klxdev/eider-command; logging is granted `uses = ["io", "clock"]`, command `uses = ["io"]`), `import logging` for `import std.log` (`log.` becomes `logging.`), and for `std.cli`: `import command`, `@[command(...)]` for `@[cli(...)]` (an attribute is named after its package, like `@[json(...)]`), `command.subcommands` for `cli.command`. eider-http (`http/server`, `http/middleware`, `http/trace`, `http/service`) and the shopping example use eider-logging. The compiler is unchanged, so is the seed; eider-analyzer's session golden lost the two std modules in its completion list.

- **New library: eider-compression (#37).** `compression` in a repository of its own (like eider-toml, eider-json, eider-http): deflate (RFC 1951), zlib (RFC 1950) and gzip (RFC 1952) with CRC-32 and Adler-32, and zstd (RFC 8878), all in Eider and needing no capability. Whole-buffer functions (`gzip.decompress`, `gzip.compress`, ...) and streams that work in chunks (`Decoder`/`Encoder` with `feed`/`write`, `flush`, `finish`, and `std/stream` Readers and Writers in `compression.streams`); `compression.codec` picks a format by Content-Encoding name. Decoding hostile input never traps (every failure is a `compression.Error` with a kind and an input offset) and `compression.Limits` (maximum output, maximum ratio, zstd window, gzip header size) stops a decompression bomb before its output exists. eider-compression's CHANGELOG has the details and what the zstd encoder does not do (no Huffman-coded literals, no dictionaries). The siblings registry (`scripts/version.sh`, `scripts/check-tools.sh`, verify's tools leg, `scripts/verify-stamp.sh`, LAYERS.md, docs/site/tooling/releases.md) lists it, so `check-siblings`, `bump` and verify treat it as the other libraries.

- New library eider-tls (#29): TLS 1.3 client and server and X.509 in Eider, over the crypto package. AES-GCM and
  ChaCha20-Poly1305, X25519 and P-256, ed25519 and ECDSA-P256 signatures, HelloRetryRequest, ALPN, SNI, client
  authentication, KeyUpdate, chain and host name verification. Interoperates with OpenSSL's s_client and s_server in
  both directions. No RSA or P-384 (the crypto package has none), no resumption, no 0-RTT; eider-http does not use
  it yet (the plan is in eider-tls docs/http-integration.md). Registered with the other libraries in the release
  scripts (version.sh, check-tools.sh, verify-stamp.sh) and LAYERS.md.

## 0.7.2

A patch: the profile-build thread-local hazard (#209), a core verify flake (#210), and the HTTP and service hardening
that lives in the libraries. eider-http and eider-rpc move to 0.7.1 (their own CHANGELOGs; both break record
constructors and module names, before 1.0); the other libraries, eider-analyzer, tree-sitter-eider and eider-profiler
stay where they are. Nothing in the language changed, so the tools are unchanged. Service rate limiting is on by
default in eider-http's `service.options()` (1000/s, burst 2000 per address).

- **Fixed: `--profile` builds kept a thread-local address across a task's park (#209).** Generated code read the shadow stack's depth through an address computed once per function (on AArch64 one `mrs TPIDR_EL0` at entry, used again at the return), and held the address of its frame in a thread's array; a task that parked and resumed on another worker popped the wrong thread's depth and stored its lines into the wrong array. Generated code now calls `ei_prof_enter`/`ei_prof_leave` in the runtime and holds no thread-local, and every task has a shadow stack of its own. `tests/core/tls_park.sh` compiles a profile build of the runtime and of a generated program for AArch64 and fails on a thread-pointer read where a park can intervene (which also found `ei_try` and `ei_chan_recv` doing it in profile builds). Validated on x86-64 and in the assembly; not run on AArch64 hardware.

- **Fixed: a flake in the core verify leg under load (#210).** `test_dns_deadline` depended on a 300 ms sleep in the lookup helper that a descheduled test thread could outlast (8 copies under 48 busy loops failed 392 of 400 runs; now 0 of 400). The test hook (`ec_dns_start` flag 64) holds the lookup until it is cancelled. `scripts/verify.sh` keeps a failing leg's output in `target/verify/` (`<leg>.out`, and `<leg>.log` with the full output of the core, std, pkg, export and run-test suites it only summarised).

## 0.7.1

A patch: a fix in the task runtime, three small language relaxations, name resolution with a deadline, the tooling
of #150 and #116, and `scripts/version.sh bump` doing the release prep. Nothing breaks. eider-analyzer and
tree-sitter-eider move to 0.7.1 (their own CHANGELOGs); the libraries (eider-toml, eider-json, eider-markdown,
eider-http, eider-rpc, eider-openapi), eider-profiler and the shopping example stay at 0.7.0, and vendor.lock keeps
its pins.

- Fixed (#204): on AArch64 the task runtime read the thread pointer once per function, so a task that parked in
  `join`, `Chan.recv` or a wait and resumed on another worker read that worker's old `held_n`: a data race that
  ThreadSanitizer reported in tests/std/tasks.ei, sync.ei and chan.ei, and a possible false `cannot wait while holding
  a Mutex`. The thread-locals are read out of line now (docs/design/lightweight-tasks.md, "Thread-locals across a
  park"); a core test checks the AArch64 code. The sanitizer result on AArch64 itself comes from CI.
  The same hazard made `ec_poll_wait` (`std/event` `Loop.poll` in a task) write its events into the output buffer of
  the worker the task had left; ThreadSanitizer showed it on x86-64 with the `ucontext` switch.
- Type arguments on method calls (#197): `x.convert[Order]()`, `Stack.new[i32]()`, `List.new[i64]()`,
  `Map.new[str, i32]()`. On `Type.f[...]` the impl's type parameters come first, then the function's own; a method
  without type parameters given some is E0405.
- An arm that needs a type above the arm that gives it (#199): `None => None` above `Some(c) => ...`, or the `then`
  branch of an `if` whose `else` has the type, no longer needs an annotation.
- Operator arguments of a call with an `inout` receiver or argument (#198): `p.add(-p.x)`, `bump(inout n, n + 1)` were
  E0301 and compile now, as a call argument did since 0.7.0. A place argument (`p.add(p.x)`) is still E0301. A test
  that expects E0301 for an operator argument has to name a place.
- `net.lookup_by(host, service, family, kind, dl)` (#59): name resolution that gives up at a deadline, in a task or a
  thread (core: `ec_dns_start`, `ec_dns_job_fd`, `ec_dns_finish`, `ec_dns_cancel`). An abandoned lookup ends when the
  system's resolver returns. The `http` client taking a host name is for eider-http.
- Onboarding (#116): `eider-pkg init [name] --template cli|lib|service|wasm` and `eider new <name> --template ...` write a
  working project of that kind with a passing test (`service` depends on eider-http at the toolchain's series);
  `install.sh --toolchain-version V` installs a given toolchain (`0.7`, `0.7.1`) after eider, and points at `eider new`.
  The project's pin is `eider = "MAJOR.MINOR"` in eider.toml, as before, which `new`/`init` write (documented in
  docs/site/tooling/eider.md, "Pinning a project's toolchain"); an exact-patch pin is declined (a patch does not break).
- The editor tooling of #150 (eider-analyzer and tree-sitter-eider repositories): rename (with prepareRename; refused when
  the renamed program would not compile), signature help, inlay hints (binding types, parameter names), workspace symbols,
  `Run test` code lenses, the quick fix "Add the missing arm", and the grammar's keywords and primitive types generated from the
  compiler's (`scripts/gen-lexicon.sh`). Declined, with the reasons in eider-analyzer's README: debug lenses, capability
  inlay hints, filling all arms at once, a workspace-wide index, generating the grammar's rules.
- `scripts/version.sh bump` (#205) now does the release prep that was edited by hand in 0.6.0 and 0.7.0: the siblings' own
  `version` lines (eider-profiler included), the `[deps.*]` pins on other siblings, the series and version text of docs,
  tests and goldens (the oracle's E0811 text, the `eiderc doc` goldens, the analyzer's session goldens), and it fails
  loudly, naming each place, where it cannot; `check` fails while vendor.lock pins another series; the tag commands for the
  six libraries and the shopping example are printed. `tests/version/run.sh` tests it against a copy (a verify leg). A minor bump from a patch release (0.7.1) rewrites the docs' `eider add ... --version 0.7.0` of a library too, which
  follow the library's version, not eider-lang's; the test fakes the libraries at the series' `.0`.

**Not done / not validated**

- #204 is fixed by reading the AArch64 assembly the compiler emits and is validated on x86-64 only (gcc, clang, ASan,
  TSan, including the `ucontext` switch) and by `tests/core/tls_park.sh`, which checks the code compiled for
  aarch64-linux-gnu. It has NOT run on real AArch64 hardware. The `ei_prof_depth` reads in profile builds have the same
  hazard and are still open.
- #198 is the operator-argument half only: a place argument (`p.add(p.x)`) is still E0301.
- #59 is core and std only; the part of eider-http that takes a host name is open (that repository).
- #150 and eider-analyzer#1 are partial. Declined: debug lenses, capability inlay hints, filling all arms at once,
  module and file rename, a workspace-wide symbol index, generating the grammar's rules.
- #116 declined an exact-patch toolchain pin (`eider = "MAJOR.MINOR"` stays).

## 0.7.0

For Eider 0.7 (`eider = "0.7"`). The language gets named and default arguments, `let PATTERN = e else`, `List[...]`
literals, type arguments at a call, `if`/`match`/blocks as call arguments and the 16-bit integers `u16` and `i16`;
std gets `std/checked`; the tooling gets `eiderc fmt --write/--check`, `eiderc test --coverage`, `--watch` for `run`
and `test`, `eiderc expand` as Eider source, and stack probes on every frame. eider-analyzer and tree-sitter-eider
follow; eider-toml, eider-json, eider-markdown, eider-http, eider-rpc, eider-openapi and eider-profiler change only
their version (they work with the 0.7 compiler as they are).

**Breaking** (a MINOR release before 1.0 may break compatibility):

- `panic` takes a `String` (#47), not a `str`; `panic("x")` becomes `panic("x".to_string())`. std/testing's
  `assert_eq`, `assert_ne` and `assert_ok` stop the test with their message as the panic message and no longer need
  `uses io`.
- The compiler's type ids moved up by two (#44): `i16` and `u16` are integer kinds 6 and 7, so `bool`, `str`, `()`, `!`,
  `String`, `f32` and `f64` have new ids (`types.BOOL` is 8). Anything that reads a type id from the compiler (IR text
  with `%t<id>`, the typed IR of `eiderc expand --ir`, a tool built on `compiler/`) sees the shift; rebuild it.
- `std/encoding`'s `u16_le`, `u16_be` return `Option[u16]` (was `Option[u32]`) and `push_u16_le`, `push_u16_be` take a
  `u16` (was `u32`).
- Some programs that were errors are legal now. An `if`, `match` or block as an argument of a call (#48) was E0103;
  an argument that is a call, in a call that takes `inout` (`xs.push(xs.len())`, #145), was E0301. A test or tool
  that expects those errors has to change; the operand and field-initializer cases stay E0103, and a place or
  operator argument is still E0301.
- A package that says `eider = "0.6"` is refused by a 0.7 toolchain (E0811).

**Not done in 0.7.0**: the rest of #150 (rename, workspace symbols, signature help, inlay hints, grammar generation);
explicit type arguments on method calls (#149 covers calls to functions); place arguments as two-phase borrows; a
`None` arm first in a `match` with no expected type (still E0409); and #2, #59, #29, #36, #37, #104 and #116.

Language and std:

- **Type arguments at a call** (#149): `decode[Order](text)`, `make[i32]()`; fewer than the function
  has leaves the rest to inference, more is E0405. A `let` annotation now reaches the callee's `Ok`/`Some`
  type through `?` (`let order: Order = decode(text)?`). eider-analyzer and tree-sitter-eider follow
  (`call_expression` has a `type_arguments` field).
- **Arms inform each other** (#143): `None`, `List.new()` and an integer literal in a `match` or `if` with no
  expected type take their type from a sibling arm (the arms above, or an `x as T` arm anywhere).
- **`panic` takes a `String`** (#47); std/testing's `assert_eq`, `assert_ne` and `assert_ok` stop the
  test with their message as the panic message (and no longer need `uses io`).
- **An argument that is a call is evaluated before an `inout` access** (#145): `svc.add("a", schema(svc.add("b", x)))`
  and `xs.push(xs.len())` check; a place or an operator argument still conflicts (E0301).
- **`let PATTERN = e else { ... }`** (#106): bind a pattern that can fail and leave the scope when it
  does (`let Some(x) = find(id) else { return Err(..) }`); the names are in scope for the rest of the
  block. The `else` block must end with `return`, `break`, `continue`, `panic` or a call that never
  returns (new error E0120). tree-sitter-eider and eider-analyzer follow.
- **`if`, `match` and blocks as call arguments** (#48): `add(if c { 1 } else { 2 }, 3)`,
  `xs.push(match n { 0 => 1, _ => 2 })`, `Point(if c { 1 } else { 2 }, y)`; an earlier argument keeps the value it had
  before the form ran. Still E0103 as an operand or a field initializer.
- **List literals** (#49): `List[1, 2, 3]`, `List["a".to_string()]` and the empty `List[]` (with a type from
  context); with an expected type the elements take its element type (`let xs: List[u8] = List[1, 2]`). `[a, b]` is
  still a fixed array. tree-sitter-eider has a `list_expression`.
- **Checked integer arithmetic** (#144): `import std.checked` adds `checked_add`, `checked_sub`, `checked_mul`,
  `checked_div`, `checked_rem` (and `checked_neg` on signed types) to every integer type; they return `Option[T]`
  where the operator would trap.
- **`eiderc fmt --write` and `--check`** (#150): rewrite a file or every `.ei` file under a directory in place
  (`eiderc fmt --write .`), or list the files whose layout would change (exit 1); files with `"""` strings are
  formatted now; eider-analyzer answers `textDocument/formatting` with the same layout.
- **`eiderc expand` prints Eider source** (#159): the specialization of a reflective body (`@[derive]`d methods) as
  the code a person would have written for that type, under a comment naming the call that asked for it; `--ir`
  prints the typed IR as before. An error inside a specialization now also says `requested by the call at
  file:line:col` (a chain through nested specializations). eider-analyzer's `eider/expand` serves the source.
- **`eiderc test --coverage`** (#158): after the tests, a per-file table of the lines of the package's modules they ran
  (and the lines they did not), `--lcov FILE` for lcov's tracefile; with no file, one report over the package. The
  counters are shared by all threads and all units of the build.
- **`eiderc run --watch` and `eiderc test --watch`** (#147; `eider run --watch` and `eider test --watch` are the same):
  rebuild and restart the program (SIGTERM, then the new build) or rerun the tests whenever a file the compiler loaded
  changes. `eiderc build --no-opt` compiles at `-O0` as `run` does.
- **A big frame can't skip the stack guard** (#196): every function has `"probe-stack"="inline-asm"`, so
  a frame larger than the 64 KiB guard (the checker has frames of 260 KiB) touches its pages in order and an
  overflow is the `stack overflow` trap (exit 101), not SIGSEGV. The 512 MiB main stack stays (measured in
  docs/compiler.md "C8.80").
- **Named arguments and default arguments** (#110): `connect("a", retries = 5)` and
  `fn connect(host: str, port: i64 = 80, retries: i32 = 3)`; a default is a literal, a negative number or a
  constant, named arguments follow the order of the parameters, new errors E0121 (a named argument that doesn't
  fit) and E0122 (a default that isn't allowed). `eiderc doc` shows defaults. eider-analyzer and
  tree-sitter-eider follow.
- **16-bit integers** (#44): `u16` and `i16` with checked arithmetic, wrapping and bitwise operators, conversions,
  patterns, `List`/`Map`/record use and the C ABI (`uint16_t`, `int16_t`); `std/encoding`'s `u16_le`, `u16_be`,
  `push_u16_le` and `push_u16_be` use `u16`, and `std/checked` covers both.
- Fixes: an error in a `test` block names its own file (#162; the compiler's recorded expectations
  that had the stale file are re-blessed); `eiderc lint` takes a module or package with no `main` (#163);
  a method chain of hundreds of calls compiles (#153: the Eider `main` has a 512 MiB stack, `EIDER_MAIN_STACK`).

## 0.6.1

A patch for the clang that builds programs. Nothing in the language, std or the siblings changes
(eider-analyzer, tree-sitter-eider, eider-profiler and the libraries stay at 0.6.0).

**Tested with clang 17.0.6, 20.1.8, 22.1.8 and 23.1.5** (upstream LLVM releases): for each, the
compiler was built with it, then the compile-fail suite, the run tests and the whole oracle
(`scripts/test-compiler.sh`: every run test again at `-O2`, under UBSan, with the allocation
counter, and so on) passed with that clang as `EIDER_LLVM_CC`. The floor stays clang 17.
`RELEASE.toml` records the versions of each release as `clang_tested`.

- **LLVM 23 float constants** (#168): LLVM 23 deprecates the old spellings of floating-point
  constants (a hex double, and `bitcast (i32 .. to float)` for an f32) for `f0x<bits>`. The
  backend writes `f0x` (16 hex digits for an f64, 8 for an f32) when the clang that builds the IR is
  23 or newer and the old form otherwise: LLVM 17 to 22 reject `f0x`. The choice is made once, in
  `driver.llvm_f0x`, from `clang --version`; `EIDER_LLVM_FLOAT=f0x` or `=hex` forces either
  (and `emit-llvm` follows the clang it finds). compiler/tests/llvm/fconst.sh runs a program of float
  edge cases in each spelling, and has clang 23 read `inf`, NaN with payloads, `-0`, subnormals and f32
  constants in both spellings as the same module.
- **`scripts/clang-matrix.sh` and the `llvms` verify leg** (#169): builds the compiler and runs the
  suites with clang 17, 20, 22 and 23 (downloaded upstream releases, SHA-256 pinned, cached in
  `~/.cache/eider/clang`; `--fetch`, `--list`, `--quick`). `scripts/verify.sh` runs it as the `llvms`
  leg (with `--quick`, for the versions other than the `clang` on `PATH`); a version that isn't
  installed is a skipped leg with the reason, and `scripts/release.sh` refuses a verify run that
  skipped it. docs/site/tooling/llvm.md, "Clang versions".
- **Release builds link with `-no-pie`** (#169, found by the matrix): an upstream clang links a
  position-independent executable by default, and the ThinLTO link of a release build (`build`
  without `run`) then failed in lld with `relocation R_X86_64_32 cannot be used against local
  symbol` on the C core that `$CC` had compiled non-PIC (Fedora's gcc and clang default to non-PIE,
  which hid it). Every upstream clang from 17 to 23 failed; none of the other suites noticed because
  `run` builds at `-O0`, without LTO.
- **`scripts/version.sh bump` in a worktree** (#184): `rewrite_series` matched `*/.claude/*` against
  the absolute path, so a bump run in a checkout under `.claude/worktrees/` skipped every `eider =
  "x.y"` pin; paths are matched relative to the repository root now. eider-example-shopping-service
  is a sibling of version.sh (VERSION at 0.6.0, `eider` pins checked and bumped); eider-http-testclient
  is not one: it is an old working copy of eider-http, not a repository of its own.

## 0.6.0

Serialization and tasks. Types serialize themselves with one `@[derive(Serialize, Deserialize)]`
into any format (JSON and TOML ship), with validation and per-field adapters; attributes are
grouped as `@[...]`; and `spawn` makes lightweight stackful tasks, so a server holds a connection
per task. A package needs `eider = "0.6"` (E0811 otherwise; the seed needed the bootstrap in
seed/README.md after a MINOR bump). Siblings: every tool and library moves to 0.6.0 (eider-analyzer
and tree-sitter-eider understand `@[...]`, `std/serial` and `@[check]`; eider-profiler reports task
waits; eider-http serves a task per connection).

**Breaking, read before upgrading** (before 1.0 a MINOR may break):

- **Attributes are written `@[a, b(key = value)]`, and only so** (#155): the bare `@name(...)` is a
  syntax error. A group goes inline or on its own lines above an item, a record field, a variant or
  (new) a fn parameter. `eiderc migrate-attrs <file>` and `scripts/migrate-attrs.sh <dir>...` rewrite
  code and Markdown; eider-analyzer and tree-sitter-eider follow (`attribute_list` node). An
  attribute's diagnostics now point at its name, not at the `@`.

- **Derivation is opt-in** (#156): a `@[derive]` trait is derived only for the records and enums that
  say `@[derive(Trait)]`, and every part of such a type must have the trait (E0833, with the path).
  Libraries with a derivable trait (eider-json, eider-openapi) are updated: see their changelogs.

- **eider-json is a format for std/serial** (#156): `json.Encode`, `Decode`, `Reader`, `DecodeError`,
  `to_json` and `from_json` are gone. A type is `@[derive(Serialize, Deserialize)]` (or has its own
  impls), goes to JSON with `json.to_bytes`/`to_string` and comes back with
  `json.from_bytes`/`from_string` (the type to read is the expected one). Errors are `serial.Error`
  (`path: message`, with no `$.`), `@[json(...)]` keeps its keys and `@[serial(...)]` is the neutral
  form. eider-rpc (`serial.Serialize` methods) and eider-openapi (`Schematic` is opted into,
  an enum without `tag` is keyed by the variant's name) follow.

- **`Error` has a third field and `deserialize_flat` a second parameter** (#165, #166, #101):
  `serial.Error` is `{path, msg, more}` (build one with `serial.error(msg)` or `serial.error_at(path,
  msg)`; `serial.errors(e)` and `serial.messages(e)` list every failure in it), and a type with its
  own `deserialize_flat` takes `inout known: List[List[u8]]` and adds the member names it takes.
  Decoding a list or a map now reports the failures of all its elements, not the first. A derived
  record with a `json(flatten)` field and a derived enum now reject unknown members like any record
  does (`unknown = "ignore"` allows them; it is a key of `serial` too now).

**New:**

- **Lightweight tasks** (#14, decisions C830 to C839, docs/design/lightweight-tasks.md): `spawn` starts
  a task, a function on a stack of its own (8 MiB of address space, a guard page, only the touched
  pages are memory) run by a pool of worker threads with work stealing. Waiting parks the task
  instead of blocking a thread: `Chan.recv` (so `Lock`, `select`, groups, pools), `join`,
  `time.sleep` and descriptor waits (`std/fd`, `std/stream`, through epoll reactors with timer
  heaps). The language, `Task`, channels, tokens and groups are unchanged. 100,000 blocked tasks
  take about 450 MiB (threads fail between 1,500 and 5,000 here), a warm spawn and join takes 1.4
  to 7 us (40 us for a thread), an echo server holds 10,000 connections at 146,000 round trips a
  second, and 262,000 idle connections (one task each) take 1.2 GiB. Tasks are stackful, not the
  compiler-generated state machines of C4. What changes for programs: a task is not preempted (a
  runaway loop or a blocking system call holds a worker; after 10 ms the runtime starts another, up
  to `EIDER_WORKERS_MAX`), a task cannot wait inside `Mutex.update` (`cannot wait while holding a
  Mutex`), and the profiler counts workers, not spawns, as threads. `EIDER_TASKS=threads` restores a
  thread per `spawn`. Also done (M3): cancellation reaches descriptor waits (`wait_cancel`, #176),
  `Parker` is a core object and `Loop` polls on the reactor (#177), an idle worker polls
  descriptors and timers itself (#175), and a listing of live tasks and `task` records in the
  profile (#178). Linux only (x86-64 assembly switch, `ucontext` with glibc); elsewhere threads.
  Not done: a kqueue reactor and aarch64 assembly for macOS/BSD, a per-spawn form for a dedicated
  OS thread (needs a compiler builtin), and M4, a stackless transform for leaf waiters (measured:
  it would save at most a third of the memory of a million idle connections; docs/runtime.md
  "Tasks: measured").
- **`fd.wait_ready2`** (`ec_fd_wait2`): wait for either of two descriptors, each with its own
  interest, with a deadline; a connection waits for its socket and a server's stop signal with no
  poller of its own (N4). In a task it parks like `fd.wait_ready`.
- **std/serial** (#100): the data model and the traits of format-neutral serialization: `Serialize`
  and `Deserialize` for types, `Serializer` and `Deserializer` for formats, implementations for the
  built-in types, errors that name the path, and `Value` with `to_value`/`from_value`. See
  docs/compiler.md "C8.61".
- **Per-field adapters** (#164): `@[serial(with = unix_millis)]` (or `json(...)`, `toml(...)`) names an
  imported module; the derived code calls its `serialize` and `deserialize` for the field instead of
  the field type's own. An `attr` key marked `@[names_module]` takes a module name; the module's
  functions are called with `attr[A](f).key.fn(args)` in derivations. docs/compiler.md "C8.63".
- **Validation attributes** (#101): `@[check(min, max, min_len, max_len, format, one_of, by)]` on
  fields, enforced when a derived `Deserialize` reads a record, all violations of a record reported at
  once with the path of each (`lines[2].qty: must be at least 1`). `format` names a validator of the new
  `std/validate` (email, uuid, uri, date, date-time, ipv4, hostname), `by` a module of yours.
  eider-openapi's `Schematic` reads the same rules into the schema, and its schema validation checks
  the formats. docs/compiler.md "C8.64".
- **TOML is a `std/serial` format** (#167): eider-toml has `toml.to_string`, `from_string`, ... over a
  complete TOML 1.0 parser (`toml.doc`).
- **`@[derive(Serialize, Deserialize)]`** (#156): serialization for your records and enums from one
  attribute vocabulary, `serial(name, skip, default, rename_all, tag)`, with `json(...)` and
  `toml(...)` overriding it per format (unknown keys are E0821). docs/compiler.md "C8.62".

**Not done** (the items stay open or are filed): tasks off Linux and the other tasks items listed
above (#14); a stackless transform (M4) only if measurements ask; the derive-based `std/config` of
#161 and the other 0.5.0 follow-ups are unchanged. Libraries: eider-http #5 (tracing, partly),
eider-rpc #1 (Connect and trait reflection for stubs), eider-openapi #1 (partly).

## 0.5.0

The runtime and the standard library grow up for services: a trap can be contained, Maps hash
with a secret seed, byte transfer across the C ABI is bulk, closures and references stop copying
what they only read, and the tools gain a linter, `expand`, test options and a command-line
library. A package needs `eider = "0.5"` (E0811 otherwise; the seed needed the bootstrap in
seed/README.md after a MINOR bump). Siblings: every tool and library moves to 0.5.0.

**Breaking, read before upgrading** (before 1.0 a MINOR may break):

- **The iteration order of a Map is unspecified** (#55): Maps hash with SipHash-1-3 under a random
  per-Map key, so the order differs between Maps and between runs. Code and tests that printed a
  Map in slot order must sort or aggregate (`Map.deterministic()` for tests).
- **`extern "c"` parameters of type `List[u8]` cross as a pointer and a length** (#63): a C
  function declared with one takes two C parameters now. `core/sys` and the core's `ec_*` ABI use
  it (`ec_in_set`, `ec_in_append`, `ec_out_copy`).
- **Closures run before their call returns capture by reference** (#4) and read-only references
  through heap memory are pointers (#1): a program that relied on the snapshot (a closure given to
  a List combinator, `Ref.read`/`update` or `Mutex.update` that sees later writes) behaves as the
  variable, not its copy.
- **eider-http**: `Request`, `Response` and `Msg` gained fields and `Config` gained `plan`; code
  that builds them by position must use field names (see its CHANGELOG).
- **New lints** (#113): `eiderc lint` is separate from `check`, but the compiler package denies
  `unused_uses`, and a package's `[lints]` table is now read (an unknown lint name in `@allow` is
  E0821).
- **`std/cli`** (#114) is new std API; `std/testing`, `std/time` and `std/task` gained functions
  (no removals).
- **Map and SipHash**: Maps run slower on the Map benchmark (1.8 times), the compiler itself no
  slower.

- **Tools and services** (#102, #103, #113, #85, #114, #30, #5; partly): `comptime embed("path")`
  embeds a package file as a `str` constant (C807); `eiderc lint` with groups, `[lints]` in
  eider.toml, the built-in `@allow(...)`, and `unused_uses`, `unused_result` and `needless_copy`
  (C808; the compiler package denies `unused_uses`); `eiderc expand` prints the specialized IR of
  reflective bodies and errors inside one name the specialization (C809); `eiderc test --filter`,
  `--bench`, `--fuzz N` and std/testing's `table`, `bench`, `fuzz`, `temp_dir` (C810); `std/cli`,
  flags and subcommands derived from a record and an enum (C811). eider-pkg accepts `[lints]`.
- **Containing a trap** (#54): `Task.catch(f)` runs a closure and gives `Ok(result)` or `Err(text
  of the trap)`; std/task has `catch`, `spawn_caught`, pools that survive a job's trap
  (`Pool.traps()`, `Future.result`) and groups whose child can trap. No unwinding: the frames the
  trap leaves are abandoned without their drops. Decisions C803, C804; docs/runtime.md "What is
  safe afterwards".
- **Seeded Map hashing** (#55): Maps hash keys with SipHash-1-3 under a key of their own made from
  OS randomness; `Map.deterministic()` for tests. **The iteration order of a Map is unspecified**
  (it differs between Maps and runs); programs and tests that printed a Map in slot order must sort
  or aggregate. Decision C805; the Map benchmark runs 1.8 times slower, the compiler itself no slower.
- **Bulk byte transfer** (#63): an `extern "c"` parameter of type `List[u8]` crosses as a pointer
  and a length; the core's `ec_in_set`, `ec_in_append` and `ec_out_copy` use it, and `core.sys`
  moves its data with them. Decision C801.
- **The driver links the crypto backend** (#64): a program that imports `core/crypto` needs no
  wrapper; `--crypto <name>`, `$EIDER_CRYPTO` or `[crypto] provider`. Decision C802.
- **Time** (#22): `Timestamp`, `DateTime` and RFC 3339 parse and format in std/time. Decision C806.
- **In-place List operations** (#16): `sort.sort_in_place`, `sort_in_place_by` and `reverse_in_place`, `insert`, `remove`, `truncate`, `remove_range`, `extend`,
  `swap`, `slice` and `List.filled`; stream buffers compact in place. Views that share a buffer
  are not done. Decision C800.
- **Closures by reference** (#4): a closure that is the argument of a call that runs it before
  returning captures the variable's address instead of a copy. Decision C763.
- **References as pointers** (#1; partly): a read-only `let` reference through a List element, a Box
  or a record with its own Drop is a pointer, refreshed after a write that may move its buffer.
  Mutable aliases are not (follow-up #157). Decision C764.

**Not done, filed as follow-ups** (the items stay open): #16 views that share a buffer (zero-copy
slices); #54 turning a handler's trap into a 500 in eider-http (only the std side is done); #1 pointers for mutable
aliases (#157); #102 embedding binary files as `List[u8]` (#160); #103 printing a specialization as
Eider source and naming the asking call (#159); #113 the copy and cycle lints (#11), lints for dependencies and a fix for `needless_copy`; #30 coverage report for
`eiderc test` (#158); #114 a reflective `std/config` (#161), shell completions and flag groups; #5 std on the new base (`sys.lit` outside the
core is gone from proc, profile and testing; the rest remains, LAYERS.md "Known limits"). Libraries:
eider-http #5 (tracing, partly), eider-rpc #1 (typed services; Connect and trait reflection for
stubs remain), eider-openapi #1 (partly).

## 0.4.0

The language gains floating point, trait objects, associated types, capability polymorphism and
automatic derive; the tools gain a formatter, sanitizer and debugger support, and the standard
library gains logging, configuration and service basics. A package needs
`eider = "0.4"` (E0811 otherwise; the seed needed the bootstrap in
seed/README.md after a MINOR bump). Siblings: every tool and library moves to 0.4.0, and
eider-json 0.4.0 has `@derive` codecs (its 0.3.1, never tagged, is folded into it).

- **Floating point** (#43): `f32` and `f64`, IEEE 754. Literals (`1.5`, `1e-3`, `2.5f32`),
  operators and comparisons that never trap (`NaN != NaN`), no mixing with integers without
  `as`, no `Ord` and no `Hash` (use `total_cmp`), float-to-int `as` traps on NaN or out of range,
  `{x:.2}` in string literals, the shortest round-trip text on print, exact parsing
  (`strings.parse_f64`), `std/math` over libm (no capability), SSE and AArch64 HFA classes in the
  C ABI, `f32`/`f64` in WebAssembly exports and imports. `Decimal` and `BigInt` are not in it.
  Programs link `-lm`. Decisions C660 to C668; guide/numbers.md.
- **Automatic derive** (#99): a trait declared `@derive` gives its default methods to every record
  and enum with no impl of it, and `is_enum_type[T]` is a `comptime if` condition. Decision C600.
- **Associated types** (#107): `type Item` in a trait, `type Item = T` in an impl, `Self.Item` and
  `C.Item` in signatures (E0602). Decision C622.
- **Calling a method by its trait** (#50): `Trait.m(x, args)`, module-qualified too; two traits
  with a method of one name no longer clash until a plain call is ambiguous (E0119, whose help
  names the qualified call). Decision C621.
- **`dyn Trait`** (#18): trait objects with a vtable, in every container and field; one printed
  dyn-compatibility rule (E0607) and E0608 for an impl method needing a capability its trait's
  doesn't declare. Decisions C643 to C646.
- **Capability polymorphism** (#46): a fn type may end in `uses cap + cap`, and a generic function
  may declare `uses E` and have it inferred from its arguments. Decisions C640 to C642.
- **`main` returns `Result`** (#12): `Result[(), E]` for any `E`; an Err is printed through `Show`
  (a `Failure` prints its chain), exit code 1. Decision C620.
- **Record fields without commas** (#76): newlines separate fields.
- **Better diagnostics** (#78): E0302 suggests `Ref[T]` or `Mutex[T]`, E0303 and E0305 suggest
  `let mut`, and an assignment to a captured variable gets its own help.
- **`eider check` and `eider test` without a `main`** (#140): a library module checks and tests;
  `eiderc test` with no file runs a package's tests. Decision C705.
- **`eiderc fmt <file.ei>`** (#9): prints the canonical layout, no options. Decision C709.
- **Debugging and sanitizers** (#25): `-g` names enum variants and describes Map members,
  gdb and lldb printers, Eider names in frames, `--sanitize[=address,undefined|thread]` and
  `--race` for `build`, `run` and `test`; the Debugging guide. Decisions C706, C707, C710.
- **Services** (#24): `std/log` (JSON lines), `std/config` (defaults, flat TOML, environment,
  flags) and `std/service` (drain on SIGTERM, sysexits-style exit codes). Decision C708.
- **WebAssembly** (#136 to #138): exports may take and return `String` and `List[u8]`, modules
  define core.sys's text helpers themselves, and the generated loader returns the module's
  `memory` and passes it to an `eider_write` override. Decisions C701 to C703.
- **Faster verify** (#134): `scripts/verify.sh` runs its legs in parallel (`VERIFY_JOBS`), and a
  green run is recorded (`scripts/verify-stamp.sh`) for the exact commits of eider-lang and the
  siblings, so a release does not repeat it. Decision C704.
- **Release**: optional crypto backends (openssl, libressl) may be skipped by `release.sh`,
  nothing else.
- **Flaky tests fixed** (#148): the timing assumptions behind the intermittent std-leg failures
  are gone; the std test runner keeps failing output and a stress script repeats the leg.

## 0.3.0

The language's metaprogramming and string release: comptime runs on an interpreter, attributes
and reflection derive code without macros, every string literal interpolates. Not compatible
with 0.2 at the source level: a plain string literal with a brace in it changes meaning
(`scripts/migrate-strings.sh` or `eiderc migrate-strings` rewrites it), and `f"..."` is gone.
Siblings: eider-json 0.3.0 has derived JSON codecs, and every sibling moves to 0.3.0.

- **Every string literal interpolates** (U29, #17): `"{name} has {n:>4} items"` formats through
  `Show`; `{{` and `}}` are braces. The seed's source was made to mean the same under both rules
  first (seed/README.md, "Bootstrapping a change in what source means"), then the packages,
  tests, docs and siblings were migrated.
- **Raw and multi-line strings** (#13): `r"..."` and `r#"..."#` have no escapes and don't
  interpolate; `"""` strings span lines and strip their indentation.
- **`defer` and `errdefer`** (#15): run a statement at every exit of the block (end, `return`,
  `?`, `break`, `continue`), in reverse order; `errdefer` only when the function returns an `Err`
  or `None`. They are contextual words.
- **Pattern matching** (#98, #105): a constant's name in a pattern compares against the constant,
  guards (`p if cond`), or-patterns that bind, field patterns (`OutOfStock(..)`), ranges, and
  `String` against a `str` literal.
- **Default methods in traits** (#45, #75): a trait method with a body is inherited by each impl
  that doesn't define it, and is checked per implementing type.
- **Automatic capability grants** (U28, #135, #141): `eider add` grants a package what it uses
  and prints it (`--confirm` asks, `--no-grant`, `--uses`); `fetch` and `update` compute each
  direct dependency's set again over every module a depender could import, narrow a grant that
  holds more, and stop on growth with a diff until `--grant <pkg>` or `--grant-all`; `eider grant`
  and `eider revoke` edit one `uses` line; `[policy]` bounds every grant. The compiler still holds
  each dependency to its grant (E0204, whose help names the command).
- **Private git dependencies** (#142): eider-pkg authenticates github.com fetches with
  `GH_TOKEN`, `GITHUB_TOKEN` or `gh auth token`, through a one-off credential helper.

- **Comptime without a C compiler**: `comptime` constants are evaluated by an interpreter of
  the compiler's typed IR (compiler/interp.ei, #7), with the built program's results and
  trap messages, no C compiler, files or processes, and no way to reach a capability.
  Checking a program with comptime constants is about 60-100 times faster
  (tests/run/comptime.ei: 561 ms to 9 ms). Constants may be declared in any order, plain constants and functions
  may name comptime constants, and `str` is a comptime constant type; a cycle is E0110 with
  a help. A value of a type with its own `Drop` can't be made during evaluation, and calls
  nest at most 1,000 deep.

- **Attributes** (#19): `attr json { name: str = "", skip: bool = false }` declares an
  attribute, a record type the package that owns it defines; `@json(name = "id")`,
  `@json(skip)` and `@alias.name(...)` put one on an item, a record field or a variant.
  Arguments are checked constants; an unknown attribute or key is an error with a fix
  (E0820, E0821), a bad argument E0822. Attributes are inert: only comptime reflection
  reads them.

- **Comptime reflection** (#20): `comptime for f in fields(T)`, `comptime for v in
  variants(T)` and `fields(v)` expand their body per field or variant while a generic
  function is specialized; `x.[f]` is the typed field, `f.name`/`f.index`, `v.matches(x)`,
  `attr[A](f)` and `has_attr[A](f)` read the rest; `comptime if` keeps one branch;
  `T(comptime for f in fields(T) { ... })` and `v(...)` build values. Errors E0830-E0832,
  and errors inside an expansion name its field. docs/site/reference/reflection.md.
  docs/site/guide/json.md shows eider-json 0.3.0's codecs, derived this way.

## 0.2.0

LLVM is Eider's only backend, and the compiler bootstraps from WebAssembly (U23, U24). Not
compatible with 0.1 at the command line: `emit-c`, `--backend` and `emit-llvm --coverage`
are gone, and building programs needs clang 17 or newer.

- **The LLVM backend** builds everything: `build`, `run`, `test`, `build --lib`, `--wasm`,
  `--profile` and comptime evaluators; no C is generated (#128). The per-type operations,
  `main`, the test driver and the exports are LLVM IR; `emit-header` still writes the C
  header of a library's `export fn`s. The target is clang's (`-dumpmachine`): x86-64
  (System V) or AArch64 (AAPCS64, new), or wasm32 for WebAssembly. Sanitizers are clang
  flags (`EIDER_CFLAGS`). Incremental builds: per-module units, an object and link cache,
  ThinLTO, `-j`, `eiderc cache` (#129).
- **WebAssembly** modules are built by the LLVM backend for wasm32 with an explicit feature
  set; `build --wasm-core` builds a program as a module whose only imports are the C core's
  functions (#126).
- **The seed** is `seed/eiderc.wasm`, the compiler as WebAssembly, with `seed/wasm2c.c`, a
  small validating translator to C: the compiler still builds from a fresh checkout with only
  a C compiler (stage0 checks programs and emits IR), and builds itself natively with clang
  (#127). `seed/eiderc.c` is gone.
- **The runtime** gains what the IR can't spell portably: handle objects for Task, Mutex and
  Chan (`ei_h_*`), the test driver (`ei_test`), `main`'s error text, Show's numbers and quoted
  text (core/RUNTIME.md). The WebAssembly libc's allocator is size-classed.
- **Libraries and tools** move to 0.2.0 with it (`eider = "0.2"`).

## 0.1.0

The first version.

- **The language** (docs/site/reference/): integers, `bool`, `str`, `()`, records, payload
  enums, tuples, fixed arrays, type aliases; monomorphized generics and traits with static
  dispatch; the operation traits (`Copy`, `Eq`, `Ord`, `Hash`, `Show`, `Iter`, `Drop`,
  `Default`) derived automatically; `Option`/`Result` with `?` and `From`; `match` with
  nested patterns, exhaustiveness and reachability, `if let`, `while let`, labeled loops;
  closures, `fn` types, `inout` parameters; `let` references and `let mut` aliases with
  exclusivity checks, `Ref[T]`; value-semantics `String`, `List`, `Map`, `Box` with
  copy-on-write and drops on every exit path; overflow and bounds traps; capabilities
  (`uses io, fs, net, clock, threads, ffi`) checked per package; `spawn`, `Task`, `Mutex`,
  `Chan`; `comptime` constants; modules and packages (`import "json"` through eider.lock);
  `extern "c"`, `unsafe`, `export fn` with C/C++ headers; WebAssembly modules. Through
  docs/compiler.md C8.25.
- **The compiler**, eiderc, written in Eider and self-hosted from `seed/eiderc.c` with only
  a C11 compiler: check, build (native, `--lib`, `--wasm`), run, test, compile-fail suites,
  lex/parse/ir dumps, caps, migrate-var, audit-refs, ide (the analysis eider-analyzer uses);
  every independent error with a stable code (E0001 to E0811), JSON diagnostics and
  machine-applicable fixes; a binary cache; tests against a recorded oracle.
- **core**: the C runtime and core (eider_rt, eider_core: buffers, OS primitives, threads,
  crypto glue against libcrypto backends), the prelude, `core/sys`, `core/os`,
  `core/crypto`, `core/version`.
- **std**: bytes, strings, utf8, fmt, encoding, io, fs, path, env, proc, child, fd, net,
  poll, event, stream, time, random, signal, sync, atomic, chan, task, heap, deque, set,
  sort, error, testing.
- **eider-pkg**: init, add, remove, fetch, update, vendor, tree, hash; path and git
  dependencies, minimal version selection, eider.lock, a content-addressed store,
  capability grants per dependency.
- **eider**, the Eider command (docs/site/tooling/eider.md; U26): `eider toolchain
  install|list|use|remove|show`, `eider self update`, `eider version`, and the selected
  toolchain's eiderc, eider-pkg and eider-doc behind `eider build|run|test|doc|new|add|...`;
  selection by `+<version>`, `EIDER_TOOLCHAIN`, eider.toml's `eider`, the default; every
  download checked against the signed SHA256SUMS before it is unpacked.
- **Releases** (docs/site/tooling/releases.md; U27): prebuilt static toolchains for
  linux-x86_64 and linux-aarch64 (cross-built, untested) on the private GitHub Releases,
  SHA256SUMS signed with minisign's Ed25519 format (release key 51439F1DFD014199);
  `scripts/publish.sh`, `scripts/release-key.sh`, `install.sh`.
- **Packages**: toml, semver, sha256, json, fuzz, http, openapi, crypto; examples kvstore
  and todo.
- **Docs**: the docs site sources (docs/site: getting started, tour, guides, the language
  reference, tooling), the design notes and decision log.
- **Versions** (C220 to C226): `VERSION`, `eiderc --version`, `eider-pkg --version`,
  `core/version`, `eider = "0.1"` in eider.toml checked by the compiler (E0811),
  `scripts/version.sh` (show, check, check-siblings, bump), the versions check in
  `scripts/check-tools.sh`, and `scripts/release.sh` (RELEASE.toml and the bundle).
