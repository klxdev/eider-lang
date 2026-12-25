# The self-hosted compiler (`eiderc`)

Status: C1 to C7 done: eiderc is self-hosted (since #127 the seed is `seed/eiderc.wasm`, the compiler as WebAssembly, with the translator `seed/wasm2c.c`), its observable behaviour is recorded in `tests/oracle/` ("C7: recording the oracle"), and the compiler builds from the seed with only a C compiler ("Bootstrap chain"). Next is C8 (the language work and the parity quirks listed in "C8 candidates"). This file owns the plan; update it as stages land.

Progress: **C1 done** (lexer, interner, diagnostics rendering; `scripts/test-compiler.sh`).
**C2 done** (parser to the AST arena, `eiderc parse` dump, parse-error corpus and AST goldens).
**C3 done** for v0 plus non-generic payload enums (`resolve.ei`, `types.ei`, `fold.ei`,
`pats.ei`, `check.ei`, `ir.ei`; see "C3: checking" below).
**C4 done** for the same language (`lower.ei`, `driver.ei`; `eiderc emit-c/build/run/test`;
see "C4: lowering" below). **C5 done** for S1–S3: checking (see "C5: checking S1–S3") and
lowering (see "C5: lowering"). **C6 done**: eiderc builds itself to a fixed point and the
seed is committed (see "C6: self-hosting"). From C7, **FFI is done** (`extern "c"`, `unsafe`, `export fn`,
`emit-header`, `build --lib`, `-l`; see "C7: FFI"), since `compiler/` reaches the OS only
through core/sys.ei's externs. **Comptime is done** (`const X: T = comptime expr`; see
"C7: comptime"). **Threads are done** (`spawn`, Task, Mutex, Chan, the `threads`
capability; see "C7: threads"). **Driver parity is done** (`test --compile-fail`, the binary
and core-object cache, work directories, `--help`; see "C7: driver"). **C7 done**: the tests'
expected results are recorded in `tests/oracle/`, and everything builds from the seed (see
"C7: recording the oracle").

## Goal

A compiler for Eider written in Eider, so that the only non-Eider code in the toolchain is
the C core (`core/`) and building the compiler from nothing needs only a C11 compiler. Done at
C7; since #127 that path goes through a WebAssembly seed, and building programs needs clang
17+ (U23, U24).

Non-goals for the first version were a new back end (it emitted portable C11 until #128,
when LLVM IR replaced it), an interpreter, incremental compilation and an LSP; the design left
room for all of them.

## Why this order

Every missing language feature (byte access on `String`, bitwise operators, capability
encapsulation, package-qualified modules, `Ok(())`, exit codes) currently forces workarounds
into `std/` and packages. Those workarounds would harden into APIs. So the compiler came
first, reaching parity with the language as the tests specify it; the language gains those
features in the compiler, and then std and packages are reworked on a correct base. The
compiler is the one program that has to live with the language's current limits.

## Bootstrap chain

Since #127 (`scripts/selfhost.sh`, seed/README.md; decision U24, Zig's approach):

```
stage0  cc seed/wasm2c.c; wasm2c seed/eiderc.wasm -> C; cc that C with core/eider_core.c
        -> a working eiderc (only a C compiler): it checks programs and emits LLVM IR
stage1  compiler/ built natively by stage0 (clang 17+ from here on)
stage2  compiler/ built by stage1
fixed points: stage1 and stage2 emit byte-identical LLVM IR for compiler/, and build
              byte-identical seeds (`build --wasm-core compiler/main.ei`)
new seed: stage2's module is written to seed/eiderc.wasm (`--seed`) with every compiler
          change, the clang that built it to seed/eiderc.wasm.clang
```

`seed/eiderc.wasm` (1.7 MB, committed as it is: no decompressor is needed) is a core module
("C7: WebAssembly"): its only imports are the C core's functions, so the translated C links
with `core/eider_core.c` and calls it directly. `seed/wasm2c.c` is one C11 file of about 1,200
lines that validates what it translates (only the MVP integer instructions, sign-ext,
memory.copy/fill, one memory and table, active segments, `ec_*` imports) and writes C that
checks every memory access, division, table call and the call depth, with no undefined or
implementation-defined behaviour; it is tested under ASan+UBSan, fuzzed, and against a native
build of an instruction test (seed/tests/run.sh). stage0 is about ten times slower than a
native compiler (emit-llvm of compiler/main.ei: 2.2 s against 0.3 s), which is fine for
building stage1 once. `scripts/ei` (the compiler every script and test runner uses) builds
stage0 into `target/eiderc-stage0` with `$CC`, and with clang 17+ builds compiler/ natively
with it into `target/eiderc`; without clang `target/eiderc` is stage0 itself, which checks
programs and emits IR but can't build them. `--from-seed` checks that the seed is current:
stage0 emits the same IR for compiler/ as the compiler it builds, and with the clang in
seed/eiderc.wasm.clang the seed is rebuilt byte for byte (another clang makes another, equally
valid, module). The rule: the compiler may only use language features that the previous seed
supports (seed/README.md).

Until #127 the seed was `seed/eiderc.c`, the C that the C backend emitted for compiler/, built
by `cc` with the C core; the chain was seed -> stage1 -> stage2 -> stage3 with a fixed point on
the C of stages 2 and 3.

## History

eiderc was bootstrapped from an earlier implementation of the language, written in Rust and
kept in a separate repository. Until C7 it was the first stage of the chain (it built stage1;
the first seed, committed at C6, came out of that chain) and the differential oracle of the
compiler tests: `compiler/` had to build with it, and eiderc was ported pass by pass to
reproduce its observable behaviour. At C7, once eiderc reached parity, that behaviour
(diagnostics, dumps, program output, headers, wasm loaders) was recorded once into
`tests/oracle/` by a one-off script (`scripts/record-oracle.sh`, commit 8446756, deleted
afterwards) and the earlier implementation was retired; nothing in this repository builds or
runs it. Where eiderc still reproduces one of its quirks for compatibility with those
recordings, the quirk is listed under "C8 candidates"; the bugs eiderc fixed deliberately have
regression tests with hand-written expected output (LEARNINGS.md, `compiler/tests/run/bug_*`).
The progress numbers in the sections below were measured against it at the time.

## Unmanaged code inventory

| Code | Today | Target |
|---|---|---|
| OS interop | `core/eider_core.c` (ABI in `core/ABI.md`) | unchanged; one backend file per OS |
| Language runtime (traps, checked arithmetic, allocation, string/list helpers, thread glue) | `core/eider_rt.{h,c}` (once C text pasted into every program) | `core/eider_rt.h` + `core/eider_rt.c` (done; contract and inventory in `core/RUNTIME.md`, tested by `tests/core/run.sh`), included by code from the self-hosted compiler |
| Per-type glue (drop/clone/equality/hash for each concrete type) | generated LLVM IR (generated C until #128) | generated (compiler output; trusted because the compiler is) |
| WASM libc shim | `core/wasm/` (written for eiderc, `core/wasm/README.md`): `eider_rt.c`, the runtime contract for wasm32, and `libc.c`, the freestanding C library | unchanged |

Moving the runtime into `core/` makes it reviewable, testable under sanitizers on its own,
and portable per target, instead of being a string inside a compiler.

## Language contract

The language is what the test suites specify, with the expected results recorded in
`tests/oracle/`:

- `tests/checks/fail` and `tests/checks/pass`: every diagnostic code with its exact position.
- `tests/run/*.ei` + `.out`: runtime behaviour, including evaluation order and traps.
- `tests/std`, `packages/*/tests`: library behaviour on top of the core.
- `LEARNINGS.md`: semantics that the tests don't pin down well (value semantics, drops on
  every exit path, left-to-right evaluation, snapshot captures).

`eiderc` must pass all of them. Generated code (LLVM IR, before #128 C) is not part of
the contract: `eiderc` can name and lay out it differently. Diagnostic codes, messages'
meaning, positions (line, column in Unicode scalar values) and `--json` output are part of
it.

## Architecture

Separate passes over flat, index-based data. Eider has value semantics with no references:
reading owned data out of a place copies it. So trees of owned nodes would be copied on every
visit. Instead every pass works on arenas of small records that hold integer ids, as in
data-oriented compilers.

```
files ──lex──> tokens ──parse──> AST arena ──resolve──> scopes, module graph
      ──check──> types arena + typed IR ──llvm──> LLVM IR ──clang──> binary
```

| Pass | Input → output | Notes |
|---|---|---|
| `source` | paths → `List[u8]` per file, file ids | spans are (file, byte offset); line/col computed only for diagnostics |
| `lex` | bytes → tokens `{kind, start, end}` | no token owns text; identifiers are interned |
| `intern` | identifier bytes → `u32` symbol | open-addressing hash table written in Eider |
| `parse` | tokens → AST arena | nodes are `{kind, a, b, c, span}`; variable-length children live in a shared `extra: List[u32]` |
| `resolve` | AST → module graph + scopes | module identity is (package, path); dotted imports (`import json`, C8.26) go through `eider.lock`; visibility (E0801), clashes |
| `check` | AST → typed IR | types interned in a type arena; monomorphization on demand; capabilities; `inout` exclusivity; exhaustiveness; const folding |
| `llvm` | typed IR → LLVM IR | ownership: clones, moves and drops are explicit IR ops before IR is printed, so order-of-evaluation and drop placement are decided once, not while printing text (`lower.ei` names the symbols and lays out the types) |
| `driver` | CLI, `cc`, cache | uses `std/fs` and `std/proc` |
| `consteval` + `interp` | resolved program → program with comptime constants as literals | each constant's evaluator program is checked, then its `__ct` runs on `interp.ei`, an interpreter of the typed IR ("C8.11") |

A compiler that fuses checking and C emission pays for it with evaluation-order and hoisting
bugs (every operand that hoists statements has to be reordered by hand). Keeping a typed IR
between `check` and `lower` removes that class of bug and is where later work (optimisation,
another back end) attaches.

Diagnostics: one list of codes (`diag.all_codes()`), human and `--json` rendering,
machine-applicable fixes. Every independent error is reported, the first exactly as a
compiler stopping at the first error reports it ("Front-end recovery", "Several errors").

## Writing the compiler in today's Eider

`compiler/` must compile with the current seed (seed/README.md), so it uses the language the
seed supports:

- Text is `List[u8]`; symbols are interned `u32`. `String` only for messages.
- No owned data in hot loops' reads: index into arenas, keep records small and flat.
- `Map` keys are integers (symbol ids, type ids). No `Map[List[u8], _]`.
- No threads, no closures in hot paths (closures copy their captures).
- `uses ffi` everywhere stays in the compiler until the next seed: the seed asks for `ffi`
  along call chains, the compiler it builds no longer does ("C8.5: capabilities per
  package"; scripts/migrate-caps.sh removes it then).
- `var` is gone (a syntax error since 0.7.5, "C8.6: references by default", "Removal of `var`"):
  a mutable variable is `let mut x = fresh`, or `let mut x = place.copy()` for an independent
  copy of a place (a `let mut` of a place is an alias). compiler/ is built by the seed with the old
  meaning of `let` (a copy) and by itself with the new one (a reference), so a `let` of a
  place whose place is written while the binding is used later takes `.copy()`, which means
  the same under both.
- A brace in a literal is interpolation (C8.28; the current seed knows it): write `{{`, a raw
  string, or (what the migration left in compiler/, core/ and std/) `\x7b`.
- None of wave 4's language (C8.15 `take`/`replace`, C8.17 escapes, C8.18 aliases, C8.20 Map
  iteration and `for` patterns, C8.21 `From`, C8.22 `while let`) until a seed has it; the
  same holds for std and packages, which verify.sh builds with the seed.

## C3: checking

`eiderc check` runs lex, parse, `resolve.load` (module graph) and `check.check`, and prints
`ok` or the diagnostics exactly as tests/oracle records them (`--json` byte for byte);
`eiderc ir` dumps the typed IR.

- **Fixed passes, fixed order.** `check.ei` runs: type templates, non-generic types,
  function names, constants, every signature, test bodies, then function bodies in *reverse*
  order (popped from a stack). This order decides which error (and which file) comes first
  in a program with several errors, as tests/oracle records it, and the order of the rest
  ("Several errors").
- **Names.** An imported module's items are named `<module name>__Name` (the stem, or since
  C8.3 `<stem>__0<package>...` for a module in a package: "C8.3: packages and modules"), and the checker sees one
  flat table. `resolve.ei` keys every name as (module prefix, symbol) in a u64 and applies
  the renaming rules (own items, function locals, patterns, tests), so a lookup hits exactly
  what the mangled name would; messages spell keys mangled and `diag.demangle` turns `a__B`
  into `a.B` for the report. Files are told apart by real path (`fs.canonical`, i.e. the
  core's `ec_realpath`), so every path to one file is one module; a module's identity is
  (package, path) ("C8.3: packages and modules").
- **Folding** (`fold.ei`) computes in a sign + 128-bit magnitude, enough for every value an
  i128 computation over in-range operands gives (E0501 messages print them).
- **Out of scope** (nothing language-level since C7; earlier, threads, comptime, WebAssembly and FFI until their C7 sections) ends checking
  with an `unsupported` diagnostic at the point where the feature would start being handled;
  everything reported before it is exact, and the test script counts such files as out of
  scope.
- **The IR** (node table at the top of `ir.ei`) is what C4 lowers: per function a table of
  locals and a tree of blocks; every intermediate value is a single-assignment temporary in
  source evaluation order, variable reads are explicit `read`s of places (local, field,
  bounds-checked element, enum payload), `&&`/`||` and `match` are lowered to `if`, `for`
  loops to `loop` with a `step` block (what `continue` runs). Constants are folded values.
- **Tests.** `scripts/test-compiler.sh` compares `check --json` with the oracle on
  tests/checks (51/74 in scope at C3, 64/74 since C5, 69/74 since FFI, 72/74 since comptime,
  all agree), tests/run (3/11, then 8/11, then 9/11, then 10/11), and eiderc's own cases
  (229 at C3, 418 since C5, 456 since FFI, 503 since comptime) in
  `compiler/tests/check` (fail cases carry `// expect:` headers for the compile-fail runner,
  `eiderc test --compile-fail`; helper modules in `lib/`); IR goldens live in
  `compiler/tests/ir`. `scripts/fuzz-check.sh` (packages/fuzz) mutates v0 programs; it holds
  eiderc to crash and consistency invariants and compares `check --json` with the seed ("C7:
  recording the oracle"); run it after checker changes.
- **Quirks once kept for compatibility with the recorded expectations** are settled: see "C8
  candidates" (#6, 0.10.2).

## C5: checking S1–S3

`check.ei` covers the rest of the language that `compiler/`, std and the packages use:
everything in them checks `ok`, as tests/oracle records, once core/sys.ei's `extern` fns are
replaced by stubs (and, since "C7: FFI", without stubs).

- **S1.** Tuples (types, literals, `.0`, patterns, `let (a, b) =`); generic types and
  functions, monomorphized on demand: a generic type is a template definition and each
  instance its own definition (types.ei; type lists are interned so instances compare as
  ids), a generic function or method one IR function per instance (`swap[i32, bool]`,
  `Option[u32].unwrap`), inferred in a fixed order (`unify_ast` from the expected type,
  the receiver, then argument by argument; E0409). Traits, impls and bounds (E0601, E0602,
  E0603), inherent and generic methods, `Self`, `?` (E0406), `if let`, nested patterns.
  Bodies are checked from a stack of pending instances, which fixes which error comes
  first. Option and Result come from **`core/prelude.ei`** (its text fixes the positions
  tests/oracle records for prelude items), which `resolve.load` reads from the toolchain root:
  `$EIDER_ROOT`, else the parent of the directory holding the eiderc binary (argv[0]),
  else the current directory.
- **S2.** String, List, Map, Box with their associated functions and methods, `len`,
  `for x in list`, list indexing, E0303 (mutating methods need an assignable receiver),
  E0409 (`List.new()`/`Map.new()` need an annotation), E0701 (Map keys), E0504 (owned
  constants), `==` without Maps. Ownership: reads borrow, storing a borrow clones, fresh values are registered in their block's frame and moved out by `take`,
  frames are dropped on every exit; it is explicit in the IR: S_CLONE, S_DROP, S_MOVE,
  S_BUILTIN; `lower` only prints it (ir.ei, "Ownership").
- **S3.** fn types, closures with snapshot captures (each body an IR function whose
  L_CAPTURE locals hold the environment; S_CLOSURE builds it), named functions as values
  (S_FNREF), calls of fn values (S_CALLV), map/filter/for_each/any/all/fold as IR loops,
  and the closure cases of E0405/E0409. `?` in an expression-bodied closure stays
  `unsupported`: checking it against the enclosing function's return type would be wrong
  (LEARNINGS.md, "C8 candidates").
- **Tests.** Every new rule has cases in `compiler/tests/check` (`s1_*`, `s2_*`, `s3_*`
  pass files, and fail files by code); IR goldens `generics`, `heap` and `closures` in
  `compiler/tests/ir` show where clones and drops go.

## C5: lowering

*History: this section describes the C backend, removed in #128 (U23); the LLVM backend
lowers the same IR with the same semantics ("Backends").*

`lower.ei` lowers every IR node of S1–S3. The checker already placed every clone, move and
drop (ir.ei, "Ownership"), so lowering only prints them: S_READ is a bitwise copy (a borrow
of owned data), S_CLONE calls the type's clone, S_DROP its drop, S_MOVE is a bitwise copy
whose source is dead. (Since C8.1 a clone of a String, List, Map or Box shares its buffer; see "C8.1: copy-on-write".)

- **Layout** (fixed where it is observable; Map behaviour is what tests/oracle records): tuples are structs `f<n>`; String is the
  runtime's `ei_String`; List[T] `{ T *d; uint64_t len, cap; }` (grows by doubling from 4);
  Map[K, V] an open-addressing table `{ K *k; V *v; uint8_t *s; uint64_t len, cap,
  used; }` (slot states empty/used/deleted, capacity a power of two from 8, grows when
  `(used + 1) * 4 > cap * 3`, keys hashed with `ei_hash_u64`/`ei_hash_str` and probed
  linearly, so lookups behave exactly as recorded; Maps have no iteration, so their order is
  not observable); Box[T] `{ T *p; }`; a fn value `{ void *env; R (*call)(void *, ...);
  void (*drop)(void *); void *(*clone)(void *); }`. A closure body is a C function taking
  the environment first; its L_CAPTURE locals are copies (borrows) of the environment's
  fields. S_CLOSURE allocates the environment struct `env_<f>` and moves the captured values
  in; S_FNREF points at a thunk `k_<f>` with no environment; S_CALLV is
  `f.call(f.env, args)`.
- **Builtins** call the runtime for String (`ei_str_from`, `ei_str_push`, `ei_str_append`,
  ...) and generated glue for the rest: `push_`, `has_` (List), `find_`, `get_`, `ins_`,
  `rem_` (Map), `new_` (Box); `pop`, `sum`, `len`, `is_empty` and `Map.get`'s Option are
  written inline; `clear` is the List's drop (which leaves it empty).
- **Glue** (`eq_`, `drop_`, `clone_`, `name_` and the above, plus `env_`/`edrop_`/`eclone_`
  per closure body and `k_` per function used as a value) is requested while the functions
  are lowered and generated afterwards from a work list, each item once, keyed by kind and
  type; only what is used is emitted, in one shared section. Every size computation goes
  through `ei_alloc_n` (overflow-checked); memory is freed with `ei_free`.
- **Stable names.** C names depend only on what they name, never on arena indexes or
  declaration order. Module identity is today's module prefix (the file stem, unique per
  program by E0808; none for the entry module), which the checker spells into every item's
  name (`stem__name`). `<h>` is 8 hex digits of a 64-bit hash of the spelled name or type:
  `t_<key>` for records and enums (`t_<key>_<h>` for instances such as `Pair[i32, bool]`),
  `ta_<h>`, `tt_<h>`, `tl_<h>`, `tm_<h>`, `tb_<h>`, `tf_<h>` for arrays, tuples, Lists,
  Maps, Boxes and fn types, `f_<name>` for functions with `.` spelled `__` (`f_Sq__area`,
  `f_geo__area`) and `_<h>` replacing the type arguments of instances
  (`f_Option__unwrap_or_<h>`), closures numbered per enclosing function
  (`f_main__closure2`, not the checker's program-wide counter), `x_<name>_<h>` for test
  blocks (`_2`, ... for repeated names), and glue `<op>_<type>`. Every global name is
  registered with what it names; two things with one C name stop `emit-c` with
  `eiderc: internal error: C name clash ...` and exit 3 (`compiler/tests/lower/clash.ei`:
  `Sq.area` and a function `Sq__area`).
- **Output order** (the per-module boundary): includes, extern prototypes (`extern_protos`:
  `extern <ret> xc_<name>(<params>) __asm__("<symbol>");`, the names registered by `name_all`
  like every other), types, prototypes, shared glue, then functions per module (entry module
  first, then the others in order of first appearance), generic instances sorted by C name,
  tests, `main` (a library build has no `main` but the `eider_<name>` export wrappers, also
  registered names; its header keeps the recorded spelling, see "C7: FFI"). Nothing in the C
  depends on paths except the trap file name, which is the
  path as given on the command line.
- **Leak check.** The runtime built with `-DEI_RT_COUNT_ALLOCS` counts live allocations, and
  generated `main` calls `ei_check_leaks()` when the program ends normally (in test mode only
  if no test failed, since a trap does not unwind), which then prints
  `eider: outstanding allocations: <n>` to stderr. ASan isn't installed here, so this is how
  drops on every exit path are checked.
- **Tests** (`scripts/test-compiler.sh`): tests/run's adt, closures, heap and heap2 now pass,
  and compiler/tests/run adds `strings`, `lists`, `maps`, `owned`, `exits`, `generics` and
  `closures2` (String building and comparison; every List and Map operation with int, bool,
  str and String keys, including rehashing; Box; nested owned data in records, enums, tuples,
  arrays and Lists; copies that don't share; drops on return/break/continue/`?`/match arms;
  generic functions, types and methods with several instances; closures capturing owned
  values, stored, copied and returned; `?` on Option and Result): 31/31 in-scope run tests
  agree with the oracle, every run is clean under UBSan at -O2 and ends with 0
  outstanding allocations ("leaks"), and `emit-c` of every run test is byte-identical twice
  and from a copy of the test directory at another path ("determinism").
- **Self-hosting** before FFI landed: with core/sys.ei's extern fns stubbed in a scratch
  copy, eiderc already compiled its own source to C that reached a fixed point and agreed
  with the first eiderc build on all 541 test programs; with FFI merged that became C6.

## C6: self-hosting

`scripts/selfhost.sh` (2026-10-30, 16 cores, gcc; at C6 the chain still started from the
earlier implementation, "History"): it builds stage1 from `compiler/` (8.3 s, mostly gcc -O2); stage1 emits C for `compiler/main.ei` (0.12 s) that is compiled into
stage2 with the driver's warning flags as errors (`-Werror`, -O2: ~10 s), stage2 does the same
for stage3, and stage2's and stage3's C are byte-identical (the fixed point; it was on the
first run, as the stubbed experiment in "C5: lowering" predicted). Then stage3 rebuilt with
`-DEI_RT_COUNT_ALLOCS` must emit the same C and report 0 outstanding allocations, and stage3
must pass the whole `scripts/test-compiler.sh` (`EIDERC=`): 756 files agree on lex/parse,
69/69 + 9/9 + 456/456 check cases, 33/33 run tests (39 runs under UBSan, 39 leak-free),
33/33 deterministic, the clash test, and all export tests. The only problem it found was in
the test script: the determinism check ran `$OLDPWD/$new`, which breaks when `EIDERC` is
an absolute path.

- **The seed.** `sh scripts/selfhost.sh --seed` writes stage3's C to `seed/eiderc.c`
  (76,780 lines, 2.1 MB, from 11.7k lines of Eider in `compiler/`); see `seed/README.md`.
  `sh scripts/selfhost.sh --from-seed` builds eiderc from it with only `cc` (10 s at -O2,
  2.9 s at -O0) and checks that it emits the seed again; `scripts/verify.sh` runs that leg.
- **The rule** from now on: `compiler/` may use only features the current seed supports, and
  the seed is regenerated with every compiler change; the chain starts from the seed
  ("Bootstrap chain").

## C7: FFI

Done ahead of the rest of C7 because eiderc's own source reaches the OS only through
core/sys.ei's `extern "c"` functions. Externs, exports, `unsafe` and the library header;
capability encapsulation ("Language work" item 5) came with
"C8.5: capabilities per package": `ffi` no longer crosses a package boundary.

- **Checking.** An `extern "c" fn` is a free function without a body, named globally
  (never module-prefixed), and `unsafe` (the parser marks it). When its signature is
  resolved (with every other concrete signature, in item order) it must be C-safe, else
  E0803: each parameter in order is not `inout` and is an integer, `bool` or `str`; the
  return type is one of those or `()`. An `export fn` must not be generic (E0805, when
  function names are registered) and gets the same E0803 check, where records made only of
  C-safe types (recursively) are allowed too. A call to an extern needs, after the callee's
  own `uses` capabilities, the `ffi` capability (E0201, with the usual fix), then an
  `unsafe` block or `unsafe fn` around it (E0802, "call to C function"); an `unsafe fn` only
  the latter. `unsafe` is lexical: a closure created inside `unsafe { }` may call externs.
  With `--lib` (and for `emit-header`) the program is a library: `main` is not required and
  at least one `export fn` is (E0805 at 1:1).
- **Not supported** (`unsupported`): an extern or
  `unsafe fn` used as a function value: checking only declared capabilities would accept it
  without `unsafe` or `ffi` (a hole; the value can then be called anywhere), so it waits for
  a language decision ("C8 candidates").
- **IR.** `Ir.externs` ({function, C symbol, parameter types}; the function has no body and
  carries the return type) and `Ir.exports` ({function, `stem__name`}), shown first by
  `eiderc ir` (golden `compiler/tests/ir/ffi`). Calls to externs are ordinary `S_CALL`s.
- **Lowering.** `extern_protos`: `extern <ret> <C name>(<params>) __asm__("<symbol>");`,
  under eiderc's own function name so it never clashes with libc headers or other
  declarations of the symbol (core/ABI.md rule 5; ELF only, Mach-O would need the `_`).
  `program_for(.., lib = true)` drops `main` and adds one non-static entry point per export,
  `<ret> eider_<stem__name>(<params>) { ei_set_file("lib"); return f(..); }`; a trap inside
  exits the process with 101 and names `lib`. `header` is the recorded header byte for byte
  (records `R_<mangled name>` with fields `f_<name>`, `extern "C"` for C++), except that
  every record gets a typedef: giving one only to parameter and return types, as recorded,
  makes a header that doesn't compile when a record is a field of another (a deliberate fix,
  compiler/tests/export/nested.ei).
- **Driver.** `emit-header <f>`; `build --lib <f> [-o name]` compiles the library C,
  `core/eider_rt.c` and `core/eider_core.c` at -O2 -fPIC, makes `lib<name>.a` (ar rcs) and
  `lib<name>.so` (cc -shared, with the `-l` libraries) next to `-o`'s path (else in the
  working directory) plus `<name>.h`, and prints `built <a>, <so>, <h>`. The
  library carries the runtime and the core, so a consumer links only it (the runtime
  symbols `ei_*` / `ec_*` are global, not static functions pasted into the C, which static
  linking resolves to one copy and which two shared Eider libraries share). `-l <lib>` (repeatable) links C libraries into `build`, `run` and `test`.
- **Tests.** The suite's four FFI files and `tests/run/ffi.ei` are in scope; 38 cases in
  `compiler/tests/check` (`*_ffi_*`: every E0803 shape for externs and exports, nested and
  imported cases, the E0201/E0802 order, unsafe scoping, E0107 between externs); run test
  `compiler/tests/run/ffi_libc.ei` (every C-safe type, unit and `str` results, an extern
  behind a module's wrapper); "export" in `scripts/test-compiler.sh`: `tests/export/run.sh`
  with `EIDER=eiderc` (C and C++ consumers, static and shared, trap exit code),
  `compiler/tests/export/run.sh` (more types, nested records, an imported module's export,
  two libraries in one program, headers as C11 and C++ with -Werror), and `check --lib` and
  `emit-header` against the oracle. `eiderc check` accepts core/sys.ei, std and
  `compiler/main.ei` (no `unsupported` left in them).

## C7: comptime

`const X: T = comptime expr` (`compiler/consteval.ei`, `import eiderc.consteval`; named
consteval since `comptime` is a keyword and no module path can name a comptime.ei). Comptime constants are evaluated between loading the module
graph and checking: `consteval.eval`, called by main.ei between
`resolve.load` and `check.check_mode` (check.ei still answers `unsupported` for a comptime
constant it is handed, so a caller that skips `eval` finds out).

- **Semantics** (as tests/oracle records them). Each comptime constant in item order: if its type isn't
  spelled as an integer type or `bool`, E0807 at the constant's name. Otherwise an
  evaluator program is checked: the program without any `main` (imported modules' too),
  test blocks or comptime constants not yet evaluated, plus `fn __ct() -> T { return expr }`
  and `fn main() uses io { print(__ct()) }` in the constant's module. Any error is reported
  as it is (so an unrelated error elsewhere in the program can surface here), except that
  E0201 with a fix loses the fix and gets the help "`comptime` evaluation can't use
  capabilities". The program is run; a nonzero exit is E0807 "comptime evaluation of `X`
  failed: <first stderr line>" (traps name the file `program`), more than one line of
  output E0807 too, and the printed value replaces the expression as a literal (`-(n)` for a
  negative value), so later comptime constants see an ordinary constant. Consequences kept
  for compatibility with the recorded expectations (C8 candidates): a comptime constant can't use a later one, and nothing outside comptime
  constants may name a comptime constant that comes later (a plain `const` naming any
  comptime constant always fails, E0110), because the item is missing from the evaluator
  of every earlier one.
- **How.** In process, with eiderc's own passes: `evaluator` copies the resolved program
  and rewrites each module's item list (the stub nodes are built in the constant's module's
  AST arena, at the recorded stub positions: `__ct` at 1:4 for E0107), `checked` runs check.ei on it, and
  `run_evaluator` lowers the IR with `lower.program_for`, compiles it with the driver's
  `cc_argv` (-O0, `$CC`, `$EIDER_CFLAGS`) against `core/eider_rt.c` and `core/eider_core.c`
  compiled once per program into a temporary directory, runs it with stdout and stderr
  captured and returns an `Outcome` (`Printed`, `Failed`, `NoBuild`). The literal is spliced
  into the original program (a new token and AST node, the constant's `comptime` flag
  cleared). A comptime constant costs a check of the program plus a C compile and link
  (~50 ms each for tests/run/comptime.ei's 4 constants).
- **Deliberate choices.** The stub is appended to the constant's module, not after the
  last item of the whole program; that is the same for the entry file, while for an imported
  module's constant only the order in which two independent errors are found can differ from
  the recording. The evaluator is built with the driver's flags (not `-O1 -w`), so
  `$EIDER_CFLAGS` applies to it too.
- **Since C8.11: an IR interpreter.** The evaluator is no longer built and run: its `__ct`
  is run by compiler/interp.ei, and the order and the restrictions above changed ("C8.11:
  the comptime interpreter").
- **Tests.** tests/checks' e0201_comptime_io, e0807_comptime_str and e0807_comptime_trap
  and tests/run/comptime.ei are in scope; 47 cases in `compiler/tests/check` (`*comptime*`:
  E0807 for each non-int type and for traps in every arithmetic op, casts, indexing,
  `panic`, `assert`, `unwrap` in the prelude, a failure in the second of two constants;
  E0201 for io, clock, ffi and a builtin; the evaluator's own errors (E0110 forward
  references, E0401, E0501, E0502, E0107 for `__ct` and for an imported `main`, E0112);
  helper modules `lib/ct_*.ei` for imported constants), and run test
  `compiler/tests/run/comptime.ei` (chains, negative values, bool, the range edges of every
  integer type, owned data, records, generics, closures and match during evaluation, an
  imported module's constants, test blocks using them).

## C7: WebAssembly

- **Checking.** `--wasm` (`check`, `emit-llvm`, `emit-header`, `build`, `run`; `test` ignores
  it like `--lib`) checks the program as a library (`check.check_wasm`: no `main`, E0805)
  whose exports take only integer, bool, String and List[u8] parameters (E0806 at the
  parameter) and return one of those or `()` (E0806 at the function; `check.wasm_memory_ty`),
  checked before the E0803 rules, which then allow no records. A String or List[u8] crosses as
  memory: llvm.ei builds that export as `eider.raw.<name>` and wasm.ei's generated C wrapper
  (core/wasm/marshal.c) exports `eider_<name>` over it (core/wasm/README.md, "Values across
  the boundary"). A program that uses a thread type (`Task`, `Mutex`, `Chan`, so also
  `spawn`) gets E0806 at 1:1 after everything else is checked (as tests/oracle records:
  the thread type is noted while checking, the error reported at the end). Until eiderc
  checks threads, `spawn` stops checking with `unsupported`, which `check_wasm` turns into
  that E0806. The compile-fail runner reads `// mode: wasm` and
  passes `--wasm` (as `scripts/test-compiler.sh` does).
- **Lowering** (#126). The LLVM backend for wasm32 (`llvm.program(..., wasm)`): the module
  says `target triple = "wasm32-unknown-unknown"`, llvm_abi.ei lays values out with 4-byte
  pointers (Map 40 bytes, fn values 20; String and List stay 24, `usize` stays 64 bits on
  every target) and uses clang's WebAssembly C ABI towards C (a single scalar leaf direct,
  other aggregates byval / sret); `strlen` is a 32-bit `size_t`. The `eider_<name>` entry
  points carry `"wasm-export-name"="eider_<name>"`.
- **Driver** (`wasm.ei`). `build --wasm` (and `run --wasm`, which also only builds) compiles
  the IR with `core/wasm/eider_rt.c` and `core/wasm/libc.c` by `$WASM_CC`
  (default clang) for wasm32 with an explicit feature set (`wasm.features`: MVP, sign-ext,
  bulk-memory, mutable-globals; the commands are at the top of wasm.ei), and writes
  `<name>.wasm`, `<name>.d.ts` and `<name>.js` (`-o`'s path, else the source's stem),
  printing `built <wasm>, <d.ts>, <js>`; a failed compile is exit 3 with the recorded
  message.
- **Core modules** (`build --wasm-core`, #126): a program with `main` built the same way with
  `-DEI_WASM_CORE` (core/wasm/README.md "Core modules"): it exports `_start` and imports only
  the C core's functions (`env.ec_*`, core/ABI.md), so a host that links core/eider_core.c
  provides files, arguments, the environment, stdio and process spawning through the same
  functions a native program calls; the ABI functions that take or return pointers
  (`ec_str_len`, `ec_str_byte`, `ec_in_cstr`) are defined inside the module. The compiler
  built this way imports 20 of them (ec_args, ec_run, ec_read_file, ...: every OS operation
  it does, process spawning included, goes through `ec_*`); it is the seed (#127). The `.d.ts` and the loader are the
  recorded text byte for byte (`emit-header --wasm` prints both: declarations, `\x01`,
  loader naming the module `@WASM@`). Only this command needs clang and wasm-ld.
- **Tests.** The two `e0806_*` compile-fail tests; "wasm" in `scripts/test-compiler.sh`:
  `check --wasm` and `emit-header --wasm` against the oracle, then
  `compiler/tests/wasm/run.sh`: `tests/wasm/core.sh` (core/wasm warning-free for wasm32 and
  as `-fsyntax-only -nostdinc` freestanding C on the host; the emitted C of the wasm tests
  likewise), `tests/wasm/run.sh` with `EIDER=eiderc`, and `compiler/tests/wasm/*.ei` (every
  integer type and bool both ways, `()` results, output through `eider_write`, traps becoming
  `unreachable` with the message printed, a line over 511 bytes) run under node against
  hand-checked `.out` files and against the recorded module (same output, same `.d.ts` and
  `.js`). Without clang's wasm32 target, wasm-ld or node the module legs print `skip`.

## C7: threads

Task, Mutex, Chan and `spawn`. Threads share data only through
these handles: everything else a closure captures is a snapshot (a copy; since C8.1 a copy-on-write one, made unique before the thread starts), and values
cross threads only by move (the spawned closure, `send`) or by copy under the lock
(`Mutex.get`, `Task.join`).

- **Checking** (`check.ei`: `spawn`, `thread_static`, `thread_method`, kept apart from the
  rest). Types `Task[T]` (T may be `()`), `Mutex[T]`, `Chan[T]` (E0111 for `()`, arity,
  bare names); `owns` is true for them, `==` is not supported (E0401, also inside Lists,
  records, ...), they can't be Map keys (E0701) or printed. `spawn(f)` needs `threads`
  (E0201, checked before anything else), exactly one argument (E0405), a closure with no
  parameters (E0401) that returns (E0401 for `!`); the closure gets no hint, so a
  value-form body needs `-> T` (E0409). `Mutex.new(v)` (E0405, hint from the annotation,
  E0401 for `()`), `Chan.new()` (E0409 without a `Chan` annotation, then E0405), `Task`
  has no associated functions (E0115). Methods: `join`, `get`, `set`, `update` (E0405
  "`update` takes exactly one closure"; the closure is checked against `fn(T) -> T` with
  that hint), `send`, `recv` (-> `Option[T]`), `close`; anything else is E0115, also a
  method a user `impl` adds to `Mutex[i32]` (the built-in methods are tried first).
  None needs an assignable receiver or a capability. Diagnostics match tests/oracle byte for byte.
- **IR** (ir.ei): types T_TASK/T_MUTEX/T_CHAN (types.ei; `task_of` also interns
  `fn() -> T`); builtins B_SPAWN, B_TASK_JOIN, B_MUTEX_NEW/GET/SET/UPDATE,
  B_CHAN_NEW/SEND/RECV/CLOSE (no new statement kinds). Receivers are borrowed operands;
  spawn's closure and the values given to `Mutex.new`, `set` and `send` are moved in;
  `join`, `get` and `recv` give owned results; `update` borrows its closure, which its
  owner drops (golden `compiler/tests/ir/threads`).
- **Lowering** (`lower.ei`, "threads"). A handle is `{ struct <name>_c *p; }` (`tk_`,
  `tx_`, `tc_` names); the shared object starts with the runtime's `ei_rc` and embeds an
  `ei_thread` + the closure + the result (Task), an `ei_mutex` + the value (Mutex) or an
  `ei_chan` of `sizeof(T)` elements (Chan); those structs are emitted after every type, so
  `type Node = { next: Option[Mutex[Node]] }` works. Glue per type only (`spawn_`/`run_`/
  `join_`, `new_`/`get_`/`set_`/`upd_`, `new_`/`send_`/`recv_`, plus drop and clone):
  every lock, wait, thread start and join is a call into core/eider_rt.c. Copying a handle
  is `ei_rc_inc`; the last drop frees the object: a Task joins its thread first (so no
  thread outlives its last handle, and the leak check at the end of `main` runs with no
  thread left), then drops its closure and result; a Mutex drops its value; a Chan drops
  the values still queued (`ei_chan_len`/`ei_chan_at`).
- **Deliberate fixes.** `Mutex.update` borrows its closure: dropping it inside the update
  as well as in the caller would free a capturing closure twice (regression test
  `bug_update_capture`). `set` and `update` drop the old value after unlocking, not under
  the lock: dropping a value can join a thread (a Task inside the Mutex), and that thread may
  need the same lock, which would deadlock. Channels, locks and reference counts are the
  core's `ei_chan`, checked pthread calls and a 64-bit atomic `ei_rc`. The core's mutex is
  error-checking, so an `update` closure that uses the same Mutex traps (`cannot lock a
  mutex`, exit 101) instead of relocking a default pthread mutex (undefined; glibc
  deadlocks). Kept: a trap inside an `update` closure in
  test mode longjmps with the lock held (core/RUNTIME.md); `contains` on a List of handles
  compares them as equal (a C8 candidate); reference cycles through handles (a
  channel sent into itself) leak, as with any reference count; a Task whose last handle is
  dropped on its own thread traps (`cannot join a thread`).
- **Tests.** tests/run/threads.ei, and the threads cases of tests/checks (except
  `e0806_wasm_threads`, WebAssembly); 38 fail and 3 pass cases `*_thr_*` in
  `compiler/tests/check`; run tests `threads_chan` (8/1/16 producers x consumers with exact
  sums, `close` waking blocked receivers, queued owned values dropped, a 6-stage pipeline),
  `threads_mutex` (16 x 2000 increments, String/record/List values under the lock, racing
  `set`/`get`), `threads_task` (owned results, joins from many threads, Tasks dropped
  unjoined, nested and recursive spawns, snapshots, 200 Tasks), `threads_handles` (handles
  in records, enums, Box, Option, Lists, channels of Tasks and reply channels, a recursive
  type through a Mutex, one fn value spawned many times), `trap_threads` (send on a closed
  channel from another thread, threads in test blocks), and the regressions
  `bug_update_capture` and `bug_get_method_arg` (`String.from_int(m.get().len() as i64)`
  once compiled to the invalid C `void tN = ;`). Each also ran 50 times under UBSan (trap mode,
  -O2), the allocation counter, clang's and gcc's TSan, and clang's ASan+UBSan, with no
  report: 8 programs x 5 builds x 50 runs, twice (before and after the error-checking
  mutex). In the suite: 41/41 run tests, 144/144 sanitizer runs, 48/48 leak-free.

## C7: driver

The rest of the driver, so every command the tests use exists in eiderc.

- **`eiderc test --compile-fail [<dir>]`** (`suite.ei`; default `tests/checks`): the
  compile-fail runner, with the lines and exit code tests/oracle records. Each `<dir>/fail/*.ei` starts with
  `// expect: CODE LINE:COL` (the header is line 1 of the file as compiled) and must fail
  with exactly that code and position; if the diagnostic carries a fix, `diag.apply_fix`
  applies it (columns in Unicode scalar values) and the fixed source must compile
  (`(fix compiles)`) or fail with another code or position (`(fix resolves it; next: X)`),
  never with the same error. `<dir>/pass/*.ei` must compile. A file containing
  `// mode: test` is checked as a test build (no `main` needed: the checker reports a
  missing `main` last, so that error alone counts as success), `// mode: wasm` as a
  WebAssembly build. The last line is the error-code coverage against
  **`diag.all_codes()`**, the one list of the language's codes (in the recorded order; a new
  code is added there with its test). eiderc's extra: a file it answers
  `unsupported` for is a `skip` line, counted in `<n> skipped (not yet supported by
  eiderc)` before the summary, neither passed nor failed. **WebAssembly mode is not in
  eiderc yet** (being added in parallel as `check --wasm`): until then `// mode: wasm` files
  are checked as programs and any mismatch is reported as `skip` (TODO in suite.ei).
  The runner runs main.ei's sequence: lex, parse, `resolve.load`, `consteval.eval`
  (comptime), `check.check_mode`. Results: `compiler/tests/check` is byte-identical to
  the recorded output (503 passed, 0 failed, coverage 38/42). `tests/checks`: 71 passed, 0
  failed, 3 skipped, coverage 41/42 against the recorded 74 passed and 42/42; the one missing
  code is E0806 (e0806_wasm_str needs WebAssembly mode, e0806_wasm_threads threads), and
  the third skip, e0409_chan (threads), has a code that other files cover. `compiler/tests/suite` holds the
  runner's own cases (wrong code, wrong position, missing header, a file that compiles, a
  rejected pass file, a fix after non-ASCII text, a fix that leads to the next error, test
  mode), whose output (5 failed, exit 1) must equal the recorded output too.
- **Cache** (top of `driver.ei`; since C8.27 the layout is build.ei's: "C8.27: incremental
  builds"). `EIDER_CACHE=off` disables it, `EIDER_CACHE=<dir>` moves it, the default is
  `$XDG_CACHE_HOME/eider`, else `~/.cache/eider`. A build compiles units (the program's C and
  the C core's two sources) to objects cached under `obj/`, each keyed by its text, included
  headers, the whole cc argv and `$CC --version`, and links them into a program cached under
  `bin/` by the objects' keys, the link command and the `-l` libraries. `run` executes a cached
  binary in place, `build` copies it to `-o`'s path (removing the old file first, so a running
  binary isn't rewritten). `EIDER_CACHE_MAX` bounds the size (LRU; `eiderc cache
  size|clean|trim`). Not in any key: the contents of external `-l` libraries and of system
  headers beyond what `--version` identifies. With the cache off the objects are made in the
  work directory.
- **Work directories.** Each compile gets its own `eiderc-<ms>-<n>` directory made with an
  exclusive mkdir, under `<cache>/tmp/`, else (cache off) `<root>/target/tmp/`, else
  `$TMPDIR` or `/tmp` if neither is writable; it is removed afterwards (kept, with the C, when
  the C fails to compile). Entries are made there and renamed into the cache, so they appear
  atomically, one file each (two processes making the same entry both succeed; the files are
  identical). Twelve concurrent `eiderc run`s on an empty cache all succeed with one object
  for the program and one build of the core ("cache" in test-compiler.sh).
- **Reusable entry points** for C built by the compiler itself (comptime): `driver.executable(c,
  file, release, libs)` returns an `Exe` (the binary's path, cached or in its work
  directory) for the caller to run, `driver.try_executable` the same for C that may not
  compile (output captured, None on failure), `driver.discard(e)` removes the work
  directory; `build`, `build_lib` and `run` keep their signatures, and `temp_dir` (now a
  work directory) and `cc_argv` stay public. With the cache on, comptime builds each
  evaluator through `try_executable`, so it links the cached core objects and an unchanged
  constant's evaluator is a cache hit: `eiderc check tests/run/comptime.ei` takes 0.29 s
  with the cache off (the core compiled once per program, as comptime did before), 0.24 s
  with only the core cached, 0.03 s when nothing changed.
- **Usage.** `eiderc --help` (also `-h`, `help`) prints every command, option and
  environment variable to stdout and exits 0; no arguments prints it to stderr and exits 2;
  an unknown option, an unknown command, a missing source file, a stray second file, `-o`/`-l`
  without a value, or `--compile-fail` with another command is a one-line `eiderc:` error
  plus a pointer to `--help`, exit 2 (unknown flags are not silently ignored). The text is
  recorded (tests/oracle/compiler/main.help, the version written `<VERSION>`).
- **Program arguments** (C300). `eiderc run <file> [options] [--] args...`: a word after the
  file that isn't an option goes to the program, and after `--` every word does, options
  included (`eiderc run server.ei --release -- --port 80`); the program sees them after its
  own path in `env.args()`. Program arguments or `--` with another command are a usage
  error (a stray second file of `check` still is one). `run --lib` and `run --wasm` only
  build and ignore them, as before.
- **Toolchain root** (C301, `toolchain.ei`). One lookup for the driver (the core it compiles)
  and resolve (the prelude, `std/...` and `core/...` imports): `$EIDER_ROOT`, else the
  nearest directory above the eiderc binary (argv[0], symlinks resolved) holding
  `core/eider_rt.h`, else the same search from the working directory (resolve then uses
  `.`, so the E0804 names `./core/prelude.ei`). Before, resolve took the directory two
  levels above argv[0] unresolved, so an eiderc at `<root>/bin/x/eiderc` failed with E0804
  for the prelude while the driver found the core.
- **Tests** (`scripts/test-compiler.sh`): "unit" (compiler/tests/unit/sha256.ei: the FIPS
  180-4 vectors, the padding edges, 100 KB), "compile-fail", "cache" (hits; the -O level,
  `EIDER_CFLAGS` and the core in the key; concurrency; no work directory left; `off`) and
  "usage".

## C7: recording the oracle

With parity reached (tests/checks 74/74, the compile-fail runner at 42/42 coverage, every
run, wasm, export and thread test), the tests' expected results were recorded and the build
moved to the seed alone ("History"), in three steps.

- **The oracle.** A one-off script recorded, for every input the differential tests compare
  eiderc against, each observable result to
  `tests/oracle/<source path without .ei>.<kind>`: 840 text files, 182 KB. Kinds:
  `.front` (the lex/parse diagnostic of a file, filtered as test-compiler.sh's front end
  does; written only when there is one: 117 files, every other .ei in the repository must
  have none), `.check.json` (`check --json`, `--wasm` for `// mode: wasm` files; 648 with the
  wasm and lib kinds), `.run`/`.test` (stdout, `--- stderr`, stderr, `--- exit <code>`; not
  for the regressions of deliberately fixed bugs, which keep their hand-written `X.out`), `.check-lib.json`,
  `.emit-header`, `.check-wasm.json`, `.emit-header-wasm`, `.node`/`.d.ts`/`.js` (the wasm
  modules of compiler/tests/wasm: node output and the files `build --wasm` writes), and
  `<dir>.compile-fail` (the runner's output for compiler/tests/check, compiler/tests/suite
  and tests/checks, then `--- exit <code>`). The checkout's absolute path (in one E0808
  message) is written `<root>`, and the tests write eiderc's output the same way before
  comparing.
- **The tests read it.** `scripts/test-compiler.sh` and `compiler/tests/wasm/run.sh` compare
  with the oracle (same commands, same comparisons, same in-scope rules as the live
  differential tests they replaced, which the whole script was checked against before the
  switch), so the tests kept their strength. A compiler/tests/wasm
  file whose first line is `// oracle differs: <why>` (long.ei: the recorded output cut
  lines at 511 bytes) must differ from its recorded node output, and is checked against its
  hand-written `X.out`. **`BLESS=1 sh scripts/test-compiler.sh`** rewrites every oracle file
  (and the lex/parse/IR goldens) from eiderc's output: that is how expected behaviour changes
  from now on, after reviewing the diff (`git diff tests/oracle`). It never rewrites a
  hand-written `X.out` or an `oracle differs` file's `.node`.
- **Everything builds with eiderc.** `scripts/ei` builds `target/eiderc` from
  `seed/eiderc.c` with `$CC` when it is missing or older than the seed or anything in
  `core/`, then runs it; eiderc links the C core itself (the old `-l eider_core` archive and
  `LIBRARY_PATH` are gone). Every runner (tests/run.sh, tests/export/run.sh,
  tests/wasm/run.sh, tests/std, tests/packages.sh, tests/pkg, scripts/eider-pkg) uses it;
  the first three still take `EIDER=<binary>`. `scripts/test-compiler.sh` tests
  `target/eiderc-next`, `compiler/` built by the seed (or `EIDERC=`), so a compiler
  change is tested before the seed is regenerated. `scripts/selfhost.sh` starts the chain
  from the seed ("Bootstrap chain"). `scripts/verify.sh`'s compile-fail leg is
  `eiderc test --compile-fail tests/checks`.
- **The fuzzer** (`packages/fuzz`, `scripts/fuzz-check.sh`) needed a second compiler. The
  previous seed is no independent oracle (it is the same source until the compiler changes),
  so the fuzzer became a crash and consistency fuzzer that needs none: per mutant, `check
  --json` ends in 30 s with exit 0 and no output or exit 1 and one diagnostic, nothing on
  stderr; `emit-c` succeeds exactly when `check` does and fails with the same code; a program
  `check` accepts builds (unless it declares an `extern "c"` fn, which may name a symbol
  nothing defines); and the built program, run for up to 10 s, is not killed by a signal
  (SIGSEGV is counted apart: unbounded recursion overflows the stack, which has no guard
  yet). The differential half stays as a regression check: `check --json` must equal a
  reference compiler's, by default `target/eiderc` (the seed), so after a compiler change
  every diagnostic the change moves shows up (`REF=none` turns it off). 2,000 semantic
  mutants (SEED 1 and 3) and 1,000 wild ones (SEED 7) pass; its first run found only
  programs with undefined externs, which led to the `extern` rule.

## IDE analysis (`ide.ei`)

`ide.analyze(entry, overlay_paths, overlay_texts)` is the API a language server
(eider-analyzer, which imports `"eiderc/ide"` through a path dependency on
`compiler/`) builds on; the contract is at the top of `ide.ei`. It runs the passes of
`eiderc check` and returns the diagnostic `check` reports, plus symbols, refs (use ->
symbol) and types gathered, also after errors (every diagnostic `check` reports, "Several
errors"). `eiderc ide <file.ei>
[--overlay <path> <text>]` prints the result for the goldens in `compiler/tests/ide`.

- **No second resolver.** Symbols come from the ASTs of every module that parsed
  (`resolve.load_from` returns the program without the imports that failed). Refs and types are
  what the checker computed: with `C.rec.on` (only `check.check_ide`) it notes each
  resolved use (node position -> declaration position) and the types of bindings and of
  identifiers, fields, calls and method calls ("IDE recording" in check.ei). Off, a note
  is one bool test and nothing else reads the recording, so check, build and the C are
  unchanged. Module refs (import paths and aliases, `alias.` qualifiers) come from the
  ASTs and `Module.aliases`.
- **Labels** (C304, #83). A loop label (`outer: for ...`, "C8.22") is a symbol of kind
  `SK_LABEL` (12) in the enclosing function, its detail `outer: for` / `outer: while`;
  `break outer` and `continue outer` are refs to the nearest enclosing loop with that label,
  found from the AST while the bodies' locals are walked (labels are their own namespace,
  and sibling loops may share one, so a label is resolved lexically, not by name).
  compiler/tests/ide/labels.ei; eider-analyzer shows them in the outline (under their
  function) and finds their references.
- **Overlays.** `resolve.load_from` reads sources through `resolve.Files`: fs.read, except
  for files whose canonical path is an overlay's (`resolve.disk()` has none). Module
  identity (packages, paths in them) is unchanged by an overlay.
- **Never exits.** Comptime constants are evaluated as in `check`; where the driver would
  exit (no toolchain, no work directory) `analyze` reports a `toolchain` diagnostic instead
  (`driver.find_root`, `driver.try_work_dir`).
- **Cost.** `eiderc ide compiler/main.ei` (the whole compiler, 27 files) takes about 0.25 s
  against 0.16 s for `check`.

## Documentation: `eiderc doc`

`eiderc doc <package dir | file.ei> [--json] [--private]` (`doc.ei`) describes an API. The
JSON form is what eider-doc reads (packages/doc; docs/site/tooling/eider-doc.md documents the
format for users). Without `--json` it prints a text listing like `go doc`.

- **What is documented.** For a directory: every `.ei` file under it, skipping `tests`,
  `examples`, `target`, `deps` and hidden directories. The files are loaded as one
  program through an entry that exists only in memory (`<dir>/__eiderc_doc__.ei`, with one
  `import "<file>" as __docN` per file, as migrate-var does). So every module's imports
  resolve as in a build, and module identity is the usual (package, path). For the
  toolchain's `core`, the prelude is one of the modules (`core/prelude`). For a file: the
  modules of the file's package that its program loads.
- **Only resolution.** It runs `resolve.load_from`, with no comptime and no checking. So no C
  compiler is needed, code that doesn't type-check is still documented, and `eiderc doc std`
  takes 20 ms.
  - Signatures are rendered from the syntax tree as Eider source: one line, canonical
    spacing, `self` without its implicit type, and `pub`, `unsafe`, `extern "c"` or `export`
    from the flags.
  - A type or trait name in a signature links to the item it resolves to. An unqualified
    name resolves to the module's own public types and traits, then to the prelude's;
    `alias.Name` resolves through the module's import aliases (as ide.ei resolves
    qualifiers). Type parameters and built-in types don't link.
  - A constant's value is its source text up to the end of its line, cut at 100 bytes.
- **Docs.** An item's doc is the run of `///` lines directly above its first line, verbatim
  after the marker and one space. A member (field, variant or method) has one when it starts
  its own line. A module's doc is every `//!` line in column 1; separate runs are joined with
  a blank line, and `doc_line` is the first line. Module docs use `//!` rather than a leading
  `//` block, so a licence header or a commented-out line never becomes a module doc. The
  file headers of std, core and the packages are now `//!` comments. The prelude's positions
  are fixed, so it got its `//!` lines in place and at its end.
- **Visibility and anchors.** Only `pub` items are documented (everything in the prelude),
  unless `--private` is given. An impl is shown unless its type or trait is a private item of
  the module.
  - An anchor is the item's name, or `Owner.member` for a member.
  - A trait impl is `impl-<Trait>-for-<Type>`, and an inherent impl is `impl-<Type>`, whose
    methods are `Type.method`.
  - A name taken twice in a module gets `-2`, `-3`, ... in item order. Public items come
    first, so `--private` doesn't change public anchors.
- **Version.** The JSON's `toolchain` is the first line of `<toolchain root>/VERSION` (empty
  without one), so a site can say which toolchain it documents.
- **Problems** in the documented modules, such as syntax errors or imports that can't be
  found, are warnings on stderr (`eiderc doc: warning: <file>:<line>:<col>: <code>
  <message>`), and the rest is still documented. A target that can't be read or loaded exits
  2.

**Tests** (test-compiler.sh "doc"):

- compiler/tests/doc/shapes is a package with two modules. It is compared with `shapes.json`,
  `shapes.txt` and `shapes.private.json`, and one of its files with `geo.json`. It has:
  - module docs in two runs;
  - an enum with variant docs, a one-line record and a multi-line record, an alias, a const
    and a trait;
  - trait and inherent impls, and a method named like a field;
  - generics with bounds, capabilities, and qualified links into std and into another module;
  - an unsafe fn, private items and a test block.
- core, std and every package under packages/ must document with no warning, and core must
  have the prelude.

**Seed.** The seed was regenerated with `doc`, so scripts/docs.sh uses `target/eiderc`. When
a compiler change hasn't reached the seed yet and `target/eiderc doc` fails, docs.sh falls
back to compiler/ as the seed builds it (`target/eiderc-next`).

## Front-end recovery

The lexer and parser can go on after an error, so every syntax error of a file can be
reported at once. The first-error APIs are unchanged: `lex.lex` and `parse.parse` report the
same error, at the same position, as before (`parse.parse` is now `parse_all` returning its
first diagnostic).

- **`lex.lex_all(src, inout names) -> Lexed2`** (`{ lexed: Lexed, diags: List[diag.Diag] }`)
  never stops. A bad character is reported and skipped (a run of adjacent ones once); an
  unterminated string ends at the end of its line; an unknown escape is reported and dropped
  (one error per string literal); an unterminated block comment runs to the end of the file;
  a too-large literal lexes as 0 with `big` set, `0x` with no digits as 0. `lex` and
  `lex_all` share one scanner (`run`), which `lex` stops at the first error.
- **`parse.parse_all(lx, names) -> Parsed`** (`{ p: P, diags: List[diag.Diag] }`) never
  stops. Errors still unwind with `?` to the nearest recovery point: a statement of a
  block, an arm of a match, or an item. There the error is recorded, the nodes the failed
  part added are dropped (the arena keeps no unreachable nodes), tokens are skipped to a
  resynchronisation point and an error node takes the part's place: `SError` for a
  statement, an `Arm` with no patterns and an `EError` body for an arm, `IError` (with the
  item's keyword and name when they parsed) for an item (ast.ei). A statement resumes after
  the next newline or `;` at its own bracket depth (tracked as a stack, so a stray `)` is
  passed over), or at a statement keyword starting a line outside any `{`; an arm after the
  next newline or `,`; both stop at the `}` that closes their block or match. An item
  resumes at the next token that starts an item (`fn` before a name, `unsafe` before `fn`,
  `type const trait impl import test pub extern export module`) at depth 0, or in column 1
  at the start of a line past unbalanced brackets. A token starting an item at the start of
  a line also ends every block and match being skipped through, so after an unclosed brace
  the next item parses as an item.
- **No cascades.** No two errors at one position (`note`); skipped tokens are never parsed,
  so they report nothing. `front.merge` drops a parser error that a lexer error explains:
  on the line of a lexer error, at or after it, or anywhere after an unterminated block
  comment.
- **`front.ei`**: `analyze(src)` runs both and returns the parse and the diagnostics (the
  lexer's, then the parser's, so the first is the one `eiderc check` reports today);
  `report(file, src)` prints them as JSON lines, then the AST dump: `eiderc parse
  --all-errors <file>` (exit 1 when there is an error). `eiderc check` and the other
  commands, `resolve.load_from` for imports and `ide.analyze` use the recovered tree, so
  checking goes on after syntax errors ("Several errors").
- **Tests.** scripts/test-compiler.sh's `recover` section: compiler/tests/recover/*.src
  (several independent errors each; `.src`, not `.ei`, so the front-end loop and the oracle
  don't see them) against their `.recover` goldens (BLESS=1 rewrites them), and for every
  `.ei` in the repository the first diagnostic of `front.report` equals `eiderc parse
  --json`'s error, and without one the dump is `eiderc parse`'s.

## Several errors

A run reports every independent error, not only the first. The rule that keeps this
honest: the first diagnostic of every program is byte for byte the one a compiler stopping
at the first error reports (code, position, message, help, fix), because nothing changes
until an error has been found; the passes only go on afterwards, and what they find is
appended in the order found. The compile-fail runner (suite.ei) still judges a file by its
first diagnostic, so its output, tests/checks' 74/74 and the 42/42 coverage are unchanged.

- **Syntax errors** ("Front-end recovery"). The entry file and every import are lexed and
  parsed with `lex_all`/`parse_all` (their diagnostics first, `front.merge`), and the
  recovered tree is loaded and checked. Error nodes are skipped without a report: `EError`
  has the error type, `SError` is no statement (and a block containing one has the error
  type, since it may have lost its last expression), an arm without patterns keeps its
  match from being judged. Nothing the checker finds on the line of a syntax error is
  reported (the parser may have misread it), nor are a missing return value or a match's
  exhaustiveness in a body or match with a syntax error, nor an unknown name in a body
  with a syntax error or a skipped statement, in a module where an item was skipped before its name, or when it is the name
  of a skipped item (`IError`'s b), nor a missing `main` or export when an entry item was
  skipped.
- **Loading** (`resolve.load_from` -> `Loaded { p, diags, fatal }`). An import that can't be
  read, or that clashes with another module's name (E0804, E0808), is
  reported and left out, and loading goes on; its prefix goes into `Program.broken`, and a
  diagnostic naming `alias.X` of such a module is a consequence (never reported). Only a
  missing prelude is fatal.
- **Comptime** (`consteval.eval_all`). A constant whose evaluation fails is reported (the
  evaluator's first diagnostic) and its `comptime` flag becomes 2: check.ei makes it a
  constant of the error type, so its uses are silent; the next constants are still
  evaluated. An error elsewhere in the program found by an evaluator is found again by the
  checker; the copy is dropped (`diag.dedup`: same code, file, position and message).
- **Checking** (check.ei, "Recovery"; `check.check_all` -> `Checked { c, diags }`, with
  `check_mode`/`check_wasm` giving the first). An error is an `Err` that stops at the
  nearest recovery point instead of ending the run: there it is recorded (naming the file
  the end of the run would name) and checking resumes with the state from before the
  failed part. Recovery points: every expression (`expr`: the failed expression stands for
  a value of the error type), every statement (a failed `let` still binds its names, to the
  error type), every function and test body, every item of each pass, every field of a
  type and every part of a signature (a field, parameter or return type that doesn't
  resolve is the error type; an unknown capability is left out). Some errors are recorded
  where they are found and checking goes on as if they weren't there: a missing capability,
  a missing `unsafe`, assigning to or borrowing something immutable, a private item (used
  as if visible), a call to an unknown or misused function or method (its arguments are
  still checked), a duplicate definition (the first is used), an impl's mismatches (its
  methods are still registered).
- **No cascades.** The error type (`types.poison`, shown `{error}`, interned on first use so
  a program without errors never has it and lowering never sees it) is compatible with
  every type (`same`), and every operation on it gives it again silently: operators, fields,
  indexing, methods, calls (no instance of a generic function is made for it, nothing is
  inferred from it), conditions, loops over it (the body is checked with an error-typed
  variable), matches (its patterns bind error-typed names and the match isn't judged for
  reachability or exhaustiveness), `?`, casts, closures where an error value is expected.
  A diagnostic that still mentions `{error}` is a consequence and is dropped, as are the
  `cascade` diagnostics produced where only a consequence is known. An "unknown ..." name
  and a missing capability (one fix) are reported once per body; a generic body is
  reported for its first instance with errors only. `unsupported` still ends checking and is
  reported only when nothing else was. A failed statement that ends a block makes its type
  the error type, so "must return" doesn't follow a failed `return`.
- **Output** (main.ei `fail`). Human: each diagnostic rendered as before, then
  `error: N errors` (one line, stderr). `--json`: one JSON object per line (JSON Lines), the
  first line the single line of a first-error compiler. At most `--max-errors N`
  diagnostics (default 100, 0: all); when some are left out a final note says so
  (`note: only the first 100 of 250 errors are shown; ...` on stderr, or a
  `{"note":"..."}` line with --json). Exit codes are unchanged (1), and nothing is lowered or
  built after an error. `ide.analyze` returns every diagnostic (no cap), and the IDE
  recording goes on after errors.
- **Tests.** The oracle (tests/oracle, `BLESS=1`) gained lines only after the first: for
  every changed file the recorded text is a prefix of the new one. compiler/tests/check/multi
  holds programs with several errors (across functions, unknown names used repeatedly, an
  error value used in later statements, errors after resolution errors, items, generics,
  comptime, the `--max-errors` cap); `scripts/test-compiler.sh` compares everything `check
  --json` and `check` print for them with the oracle (X.check.json, X.check.err). The
  fuzzer holds every line of `check --json` to be a diagnostic, none repeated, and only the
  first line to equal the reference compiler's.

## C8 candidates: parity quirks to fix deliberately

eiderc kept a list of behaviours only for compatibility with the recorded expectations in
`tests/oracle/`. They are settled (#6, decision C948; 0.10.2 fixed the last of them):

- `Enum.Variant` names a variant of any enum, with or without a payload, as a value and as a
  pattern, also for an enum of an imported module and inside it (tests/run/enum_qualified.ei).
- `x /= 0` and `x %= 0` are E0502, as `x / 0` is.
- A trap during compile-time evaluation names the entry file, not `program` (`ir.Ir.entry`).
- `?` in a closure without a block body returns from the closure when its return type is known,
  else E0409 (tests/run/closure_try.ei).
- An `extern "c"` or `unsafe fn` is not a value: E0802 (tests/run/extern_closure.ei shows the
  closure to write instead).
- Library header: a record is `R_<mangled name>`, or `<library>_R_<mangled name>` for a C file
  that defines `EIDER_<LIBRARY>_PREFIXED` before the include, so two libraries exporting records
  of one name can be included together (compiler/tests/export/clash.c).
- WebAssembly loader: `u32` results are numbers up to 2^32-1, and `u64`/`usize` results BigInts
  up to 2^64-1 (`>>> 0`, `BigInt.asUintN`).
- Fixed earlier: errors in an imported module's test blocks and E0801 name the right file; a
  local in a test block shadows the module's item; registering an impl no longer replaces `Self`
  inside other names and impls on fn types match receivers; constants in any order; `contains`
  on a List of handles is E0401 (handles have no equality); a program that shadows a language
  trait can still implement it; the header include guard; the `x` parameter clash in the loader.
- Runtime: `ei_now_ms` is the monotonic clock in ms (it was processor time, `clock()`, until layer/core-os; core/RUNTIME.md).

## C4: lowering

*History: this section describes the C backend, removed in #128 (U23); the LLVM backend
lowers the same IR with the same semantics ("Backends").*

`lower.ei` turns the IR into one C11 file; `driver.ei` compiles and runs it.

- **One C statement per IR statement.** The IR already fixes evaluation order, so lowering
  never hoists or reorders. Bounds checks are separate statements before the statement that
  uses a place (`(void)ei_idx(i, n, line);`, outermost index first), so nested indices check
  left to right. Every trapping operation calls the runtime (`ei_add_i32(a, b, line)`,
  `ei_s2u(...)`, `ei_trap(msg, line)`); the generated C defines no runtime functions of its
  own, only per-type glue (since C5: generated once per type and only when used; see
  "C5: lowering").
- **Names** cannot collide with each other, C keywords, reserved identifiers or the runtime
  (`ei_*`, `ec_*`), and since C5 depend only on what they name ("C5: lowering", "Stable
  names"; at C4 they were arena indexes, `t<id>_`/`f<i>_`). Locals are `l<i>[_<name>]` for
  local `i` of the current function (parameters first), `s<n>` is a loop's `continue` label.
  Members are `f<n>` (fields) and `v<n>` (variant structs).
- **Layout.** Records are structs; arrays are `struct { T a[N]; }` so they copy by value;
  every enum is `struct { uint32_t tag; union { struct { ... } v<n>; ... } u; }` (no union
  when no variant has fields); `str` is `const char *`; `bool` is C `bool`; integers are the
  `<stdint.h>` types (`usize` = `uint64_t`); `inout` parameters are pointers. Every struct
  type is forward-declared, then defined after the types it contains by value. Every local is declared at the top of its function with a zero
  initializer, so there is no uninitialized read and nothing for `-Wmaybe-uninitialized`.
  Loops are `for (;;)`; `continue` is `goto s<n>` when the loop has a step block (a `for`
  loop's increment), else C `continue`. Non-unit functions end in `ei_unreachable()`.
- **Warnings.** The C compiles with `-std=c11 -pedantic -Wall -Wextra -Werror` except the
  unused-function/variable/parameter warnings. Comparisons whose result the type's range
  fixes (`x >= 0` on an unsigned type, `x <= MAX`) are written as constants (gcc's
  `-Wtype-limits`); `?` in string literals is escaped (`\?`), so no trigraph forms.
- **`main`.** `ei_set_file("<path as given>")`, then the Eider `main`. With `--test` (and for
  `eiderc test`) the test driver instead: `ei_set_trap_jmp`, then for each test block in
  program order `test <name> ... ok` or `FAILED` plus the trap text, then
  `\n<n> tests, <k> failed`, exit 1 if any failed (the recorded format).
- **Driver.** `emit-c <f> [--test]` prints the C; `build <f> [-o out]` writes an -O2
  executable (default: the source's stem in the working directory); `run <f> [--release]`
  (-O0, or -O2) and `test <f>` (-O0) build in a fresh work directory (since C7 under the
  cache or `target/`, see "C7: driver"), run the program with inherited stdio, remove the
  directory and exit with the program's code. The C is compiled with `$CC` (default `cc`),
  `-pthread`, extra flags from `$EIDER_CFLAGS` (split at spaces), and linked with the C core
  (`core/eider_rt.c` and `core/eider_core.c`, since C7 as cached objects). If it does not compile, the
  C is kept and eiderc exits 3. **Toolchain root** (the directory holding `core/`):
  `$EIDER_ROOT`, else the nearest directory above the eiderc binary (argv[0], symlinks
  resolved) that contains `core/eider_rt.h`, else the same search from the working
  directory. That needs no build-time configuration: `target/eiderc` in a checkout finds the
  checkout, and an installed eiderc needs `EIDER_ROOT` (or a `core/` above it). resolve finds
  the prelude and std the same way (`toolchain.ei`, C301; before, it took the directory two
  levels above argv[0]).
- **Tests** (`scripts/test-compiler.sh`, "run" and "sanitize"): every in-scope program in
  tests/run and compiler/tests/run (19 of 27 at C4, 31 of 34 since C5) must match the
  recorded stdout, stderr and exit code under `run`, and under `test` when it has test
  blocks, with `-Werror`; then again at `-O2 -Werror` under UBSan in trap mode. eiderc's
  own run tests cover every operator per int type with every trap and the wrapping edges
  (`arith.ei`, `traps.ei` with 109 trapping test blocks, `limits.ei`), evaluation order,
  payload-enum matches, `inout`, constants, modules, control flow, test blocks, and traps
  in `run` (stderr, exit 101).
- **Deliberate fixes**: the bugs in LEARNINGS.md are fixed and
  have regression tests with hand-written expected output (`compiler/tests/run/bug_*.ei` +
  `.out`): `len(e)` evaluates `e`; `let p = match r { V(p) => p }` assigns `p`; `else if`
  conditions with temporaries; `??(` in strings
  stays `??(`. A program killed by a signal makes `eiderc run` exit 128 + signal (not 1);
  `build` without `-o` writes to the working directory (not to a temporary directory); the binary cache keys with SHA-256 over more inputs and lives in subdirectories
  of the cache directory ("C7: driver"); driver messages start with `eiderc:`. Kept for compatibility with the recorded expectations: an imported module's unit enum prints its mangled name
  (`geo__South`), and trap messages always name the entry file, even for a trap in an
  imported module.

## Backends

The LLVM backend (issues #92, #96, #125 and #128, U21, U23, C260-C269, C340-C346, C440,
C447-C452) is Eider's only backend: `llvm.ei` lowers the typed IR to textual LLVM IR, which
clang builds, for `build`, `run`, `test`, `build --lib`, `--wasm`, `--wasm-core`, `--profile`
and comptime evaluators (`emit-llvm` prints it; user documentation in
docs/site/tooling/llvm.md). It is ordinary compiler code built by the seed, so building eiderc
needs no LLVM; eiderc checks before every build that clang is LLVM 17 or newer
(`driver.llvm_cc`; exit 3 with a message otherwise). Until #128 a C backend (`lower.ei`
writing C11) was the default and the seed's form, and this backend wrote only the functions
it could lower, leaving the rest, the glue, `main` and the test driver to a "C half"; that is
all gone. `lower.ei` keeps the C names and layouts (llvm.ei's symbols, and `emit-header`'s C
header for `export fn`s, which is interop, not a backend) and the facts about types the
backend asks.

**The module.** Every function with a body becomes a `define`; a construct the backend can't
lower is an internal error naming the function. The per-type operations are glue functions in
the module (`glue_all`, C447): drop, clone, `.copy()`, copy-on-write `uniq_`, `own_` (before a
value crosses threads), `==`, Ord, Hash, Show (with `ei_str_push_quoted` for text inside a
value), variant names (a constant table), the List and Map operations, Box/Ref/record buffers
(the shared-buffer counts inline), closure environments (`edrop_`/`eclone_`/`eown_`) and
thunks, Default, and the thread handles over the runtime's handle objects (`ei_h_*`: a count,
a lock, a thread and a channel the runtime lays out, with the program's data after them, so
the IR never depends on `pthread_mutex_t`'s size). Each is asked for where it is used
(`gneed`) with the C convention of that call, defined `internal`, and built until no new glue
is needed. `main` hands `ei_main_body` (the trap file table, the profiler's start, the Eider
`main` and its result as an exit code or `error: ...`) to the runtime's `ei_main`; the test
driver runs each block through the runtime's `ei_test` (which owns the setjmp) and ends with
`ei_tests_done`; a library's `eider_<name>` entry points have the header's C convention. The
module comes back in parts (`Out.head`, the type definitions, then each function's text,
`Out.owner` its IR function or GLUE), which llvm_units.ei cuts into units.

**Build.** Since C8.27 the module is cut into units (one per module, the generic instances in
16 shards, and one for the glue and the entry points; llvm_units.ei), each compiled by clang
(the sanitizer, `-g` and `-O` flags of `EIDER_CFLAGS` too; with a sanitizer that instruments IR
every function carries its attribute, "C8.122") in parallel and cached; the C core's
two sources are compiled by `$CC`; a release build uses ThinLTO with lld and lld's cache
(C396). `EIDER_LLVM_LTO=0`, no lld, and `build --lib` link plain objects; `-g` and `build
--lib` build the module as one unit. The program is cached by its objects ("C8.27:
incremental builds"). A `--profile` build compiles the core with -DEI_RT_PROFILE.

**Targets** (C448). The target is the one clang builds for (`$EIDER_LLVM_CC -dumpmachine`;
x86-64 without clang), or wasm32 for `--wasm`/`--wasm-core`; it chooses llvm_abi.ei's C
convention: System V x86-64, AAPCS64 for aarch64 (a scalar direct and not extended, a
composite of up to 16 bytes as an integer of its size or `[2 x i64]`, a larger one as a pointer
to a copy the caller makes, a larger result through `sret`), or clang's WebAssembly ABI. The
layouts are the same on x86-64 and AArch64 (LP64). compiler/tests/llvm/a64.sh compares the
AArch64 signatures of abi.ei's exports with clang's for the same C prototypes, so a
cross-built tool (zig cc -target aarch64-linux-musl as clang, scripts/release.sh) calls the C
core correctly; there is no AArch64 machine here to run one.

**Calling conventions.** A call from Eider to Eider uses an internal convention (C340):
every native function is `define internal @<name>.i`. Its parameters are classified as the
System V ABI classifies them, except that an aggregate the C ABI would copy onto the stack
(byval: over 16 bytes, or out of registers) is passed by reference, and registers are not
counted. The callee never writes through that reference; a function that writes such a
parameter copies it first. Glue calls a trait `impl` through the internal convention too;
the C convention is for the C core and runtime, `extern "c"` functions, exports, and closure
bodies and thunks, which are only called through fn values.
This reverses part of C262. The profile of round one showed why: a borrowed record such as
check's 3 KB context was copied byval on every call, and external linkage stopped clang from
doing what it does with the C backend's static functions (argument promotion, inlining a
function called once, dropping the copies). `llvm_abi.ei` still holds the C layout of every
type, the same layout `lower.ei` declares: records and tuples are structs, an enum is
`{ i32 tag, [n x iA] }` with a struct per variant, String/List/Map/Box/fn values/handles
are the C structs. It also holds the System V x86-64 classifier, memoized per type. A type
is flattened into scalar leaves, and anything over 16 bytes is MEMORY. Each eightbyte gets
the merge of its leaves' classes (the general psABI merge, unit-tested with SSE leaves,
although Eider has no floating-point type yet). An INTEGER eightbyte is passed as an
integer of its bytes (`i64`, or `i8`..`i56` for the last one, as clang does). MEMORY
arguments go `byval`, and MEMORY results go through `sret`. An aggregate that needs more of
the six integer registers than are left goes `byval` as a whole. bool and u8 are
`zeroext`. compiler/tests/llvm checks this against the C compiler: records of 2 to 24
bytes with padding, nesting, a str, register exhaustion, and both directions (C export
wrappers into LLVM IR, and the runtime's functions); AAPCS64 and wasm32 are above ("Targets").

**Semantics.** One IR statement lowers to the same operations the C backend performs, in the
same order: bounds checks first (outermost index first), then copy-on-write `uniq_` calls,
then the operation. Locals (C341): a definite-assignment walk over the structured IR finds
the locals that may be read before the whole local is assigned, and only those are zeroed at
entry, as C's `= {0}`; a scalar local that one statement assigns, that no place is rooted
at, and that is read only after that assignment, is an SSA value with no alloca. The walk
was checked by filling every unzeroed alloca with 0xAA (a volatile memset): the differential
suite, and the compiler built that way reproducing its own C and IR, were unchanged. Scalars
are SSA values between statements (bool is `i1` in registers and `i8` in memory),
aggregates are copied with `llvm.memcpy`, and the IR's structured S_IF and S_LOOP become
labelled blocks. Nothing is undefined behaviour. Checked `+ - *` use
`llvm.{s,u}{add,sub,mul}.with.overflow`, and `/ %` check zero and MIN / -1. Shifts check the
count with one unsigned compare, conversions check the source widened to 64 bits, and
indices are an `icmp uge`. Each check branches to a call of the runtime's `ei_trap` with the
C runtime's message and the same encoded line (file index * 2^20 + line, "C8.16"), so traps
print, exit 101 and longjmp under `test` exactly as in C. Flags only restate what a check or
a language rule proved (C342): past its trap branch a checked operation is `add`/`sub`/`mul
nsw` (signed) or `nuw` (unsigned), a negation `sub nsw`; every GEP is `inbounds` (a field of
a value of its type, an element after its bounds check), except an element address among a
closure call's `inout` arguments, which neither backend checks; the builtins' own loop
counters are `add nuw nsw`. The internal convention's parameters say what the language
guarantees: scalars are `noundef` (nothing is read before it is written), an `inout` pointer
is `noalias` (C8.6: E0301 makes it exclusive, and the caller makes its path unique first)
and `dereferenceable`, a by-reference record is `noalias nocapture readonly` (call_internal
copies it to a temporary of its own if the same local is also an `inout` root or the
destination), and `sret` is `noalias`. No `exact`, no flags on shifts, and none of LLVM 18's
newer flags while the minimum is LLVM 17. compiler/tests/run/llvm_opt*.ei trap in loops
whose induction variables the flags describe, with the C backend's messages and lines.
Per-type operations call the module's glue. The hot helpers are inline IR: `ei_idx`, checked
arithmetic, the conversions and shifts, `ei_hash_u64`, the shared-buffer counts and the Ref
access checks.

**Debug info** (`-g`): a DICompileUnit (`DW_LANG_C11`, since DWARF has no code for Eider),
a DIFile per module, a DISubprogram per function (its Eider name, and its C name as
the linkage name), a DILocation per statement from the IR's line, and a DILocalVariable for
every parameter and named local that has an address (`llvm.dbg.declare`). Types are
described from the C layouts: integers, bool and str as base and pointer types, arrays,
records and tuples with their members' names and offsets, an enum as its tag plus one member
per variant with a payload (at the union's offset), String and List with their pointer,
`len` and `cap`; other handles are sized structures. The line table names the `.ei` files,
so a debugger can break on an Eider line. compiler/tests/llvm/run.sh builds
compiler/tests/llvm/dwarf.ei at -O0 with `-g` and finds every parameter, local, member and
type name with a frame location (llvm-dwarfdump, else `readelf --debug-dump=info`; gdb and
lldb are not installed here). At -O2 the variables of inlined functions are optimized away.

**Tests.** Until it became the default (C440), `scripts/llvm-diff.sh` ran every
run test through both backends and required byte-identical stdout, stderr and exit codes at
-O0, -O2 (with LTO), with `-DEI_RT_COUNT_ALLOCS` and under ASan+UBSan; it is gone (C440).
The reference is now the recorded oracle: scripts/test-compiler.sh's run, sanitize and leaks
legs build every run test with the LLVM backend and compare it with tests/oracle's `.run` and
`.test` files. compiler/tests/llvm/run.sh (verify.sh's "llvm" leg, skipped with the reason
when clang 17+ is missing) checks the C ABI, the AArch64 signatures (a64.sh) and the DWARF;
scripts/selfhost.sh checks that two stages emit byte-identical IR for compiler/main.ei.

**Measurements** (taken with the comparison scripts/llvm-bench.sh had then; it now times
the LLVM backend alone. 2026-10-31, x86-64, clang 22.1.8 for both backends, median of 7 runs, EIDER_CACHE=off, a shared and busy machine: compare within a
row, not across days).

Round two (#96): compile time in ms. `emit` is the front end plus lowering (emit-llvm also
writes the C half). `build` adds clang on the `.ll` and `$CC` on the C, or `$CC` on the whole
C; LLVM -O2 includes LTO.

| program | emit-c | emit-llvm | C -O0 | LLVM -O0 | C -O2 | LLVM -O2 |
|---|---|---|---|---|---|---|
| tests/bench/list_copies | 4 | 4 | 194 | 232 | 442 | 461 |
| tests/bench/state | 4 | 4 | 194 | 234 | 499 | 510 |
| tests/bench/str_append | 3 | 3 | 187 | 223 | 418 | 436 |
| compiler/main.ei (1378 functions) | 309 | 428 | 2345 | 1640 | 23235 | 24185 |

Run time of the -O2 binaries in ms. `self` is the built compiler running `emit-c
compiler/main.ei`. The three bench programs finish in a few ms, too fast to compare.

| program | C | LLVM | LLVM/C |
|---|---|---|---|
| list_copies | 4 | 3 | 0.75 |
| state | 3 | 3 | 1.00 |
| str_append | 5 | 5 | 1.00 |
| self | 335 | 254 | 0.76 |

What each step bought (the compiler's run time, `emit-c compiler/main.ei`, medians of 7-15
interleaved runs on the same machine; round one: C 258-305, LLVM 369-428):

| step | LLVM/C |
|---|---|
| round one | 1.40-1.43 |
| internal convention alone (locals still zeroed) | 1.56 (no gain: the memsets kept the copies alive) |
| definite assignment alone (C convention) | 1.16 |
| both (C340, C341), no LTO | 0.95 |
| plus nsw/nuw/inbounds (C342), no LTO | 0.95 (under 1% on the compiler) |
| plus SSA scalars, no LTO | 0.94 |
| plus LTO in the driver (C343) | 0.76-0.79 |

The profile behind it (a SIGPROF sampler with frame-pointer stacks, since perf isn't
installed): in round one the LLVM build spent twice the C build's time in libc, nearly all
of it memcpy called from check.expr, check.call_decl and their kin, which copied the 3 KB
checker context byval on every borrowed call, inside 35 KB frames whose locals were all
zeroed at entry; with LTO alone (round one's 1.37) push/clone/drop of List[u8] still were
not inlined into lower.emit.

emit-llvm against emit-c (the same -O2 compiler, interleaved): 3.4x in round one, then 1.99
with the internal convention and SSA scalars (the IR shrank from 16.3 to 10.8 MB), 1.70 once
the C half stopped lowering the native bodies (C344), 1.61 with instructions written in place,
1.53 with the module in parts, 1.42 with the conventions memoized, and 1.39 in the table
above (9.6 MB of IR against 5.3 MB of C; writing it to stdout is a tenth of emit-llvm).

LLVM -O0 builds the compiler in 70% of the C time (clang -O0 on 9.6 MB of IR is faster than
on 5.3 MB of C, and the C half is small); at -O2 with LTO the two take about the same time
(LTO's link is single-threaded; without LTO the LLVM build takes about 60% of the C time).
The recommendation on graduating (C346) was an opt-in backend; the user made it the default
and the only one (U23, C440). Still to do: arm64, `--profile` through the LLVM backend, TBAA (clang's type-based aliasing,
which the IR doesn't give LLVM yet), and DWARF for SSA values and inlined frames.

## Compile speed

Measured 2026-10-30 (16 cores, gcc, one run each). The front end is cheap: about 1 ms per 100
lines for lex+parse+check+emit (a 527-line program checks in 4 ms; parsing the 2,026-line
check.ei takes 17 ms). End to end the C compiler dominates: building eiderc itself (7.5k lines
of Eider -> 17.4k lines of C) is 0.23 s front end + ~5 s gcc -O2 (1.2 s at -O0); `eiderc
build` of a 76-line program takes 313 ms (with the core compiled into every program; see below).

Since C8.1 (copy-on-write, measured 2026-10-30 with `scripts/bench.sh`): eiderc's own front
end and lowering (`emit-c compiler/main.ei`, 16.6k lines of Eider -> 105k lines of C) take
144 ms instead of 212 ms, a third less: every copy the checker places (an S_CLONE of a
String, List, Map or Box, or of a record holding them) used to be deep and is now a count
increment. gcc still dominates a build of eiderc.

Where eiderc's own time goes, from its profile (`sh scripts/profile-compiler.sh`: eiderc built
with `--profile`, `emit-c compiler/main.ei`, 2026-10-31; docs/runtime.md "Profiler"). Of the 36
CPU samples at 99 Hz (few: the shares are rough; EIDER_PROF_HZ=999 for more), about a third is checking (`check.check_all`), two fifths lowering
(`lower.emit`), a fifth loading and parsing (`resolve.load_from`); the hottest single
functions are `check.expr`, `lower.put` and `sys.lit` (about a tenth each). The memory profile
is the more useful one, since its counts are exact and the same on every run (`--check` gates
them): 2.13 M allocations and 145 MiB for one compile, peak heap 47.5 MiB.

| Hot spot | Count | Why |
|---|---|---|
| `sys.lit` (core/sys.ei:43) | 1.36 M allocations, 27 MiB | every `str` literal turned into a `List[u8]` one byte at a time through the C core (the push loop also grows the List); lowering calls it for each piece of C text |
| List growth of the big buffers (`parse.add`, `lex.run`, `bytes.append` for the output) | 21 MiB, 19 MiB, 27 MiB in a few hundred doublings each | arenas and the output grow by doubling with a copy each time; reserving from the input size would remove most |
| `.copy()` | 1.7 M calls, 25 MiB | mostly the lexer's and parser's `let x = place.copy()` (lex.run:376, parse.bit_expr), each a shallow copy, plus `bytes.from_u64` |
| `bytes.from_u64` | 441 k allocations | `putn` of numbers in the C text |
| copy-on-write unshares | 4,515, 0.7 MiB | small: `intern.intern` (the interner's table, twice, 0.5 MiB) and the checker's `lv_loop`; C8.1 did its job |

So the next compile-speed work is in the text output (a `str` append that doesn't go through
`sys.lit`, and numbers written without a temporary) and in sizing the arenas, not in the
checker's copies.

**Measured again 2026-12-09** (0.10.2 and the changes of "C8.117"; 4 cores, shared, Linux 6.1,
clang; compiler/ is now 48.1k lines of Eider, with the std and core modules it imports 59
modules and 2.15 MB of source, which become 18.5 MB of LLVM IR; a cold build compiles 71 objects). Wall times are medians of 11 to 15 runs, given as the
range of the medians of two or three rounds, since the machine is shared and one round's median
moves by ~5%; instructions and cycles are the user-mode hardware counters
(`perf_event_open`, minimum of 7 to 9 runs: instructions repeat to 0.2%, cycles to ~2%);
allocations are counted by an `LD_PRELOAD` wrapper of `malloc` and `realloc` and by the
profiler, which agree (5.67 M). `before` is 0.10.2 as released, `after` this compiler; the tree and both
compilers on a local disk (ext4), the cache warm, so a `build` is a no-op build (every unit and
the link are cache hits):

| `compiler/main.ei` | wall before | wall after | instructions | cycles | `malloc` + `realloc` calls | bytes asked of `malloc` |
|---|---|---|---|---|---|---|
| `check` | 0.368-0.375 s | 0.355-0.357 s | 2.007 G -> 1.903 G (-5.2%) | 1.519 G -> 1.408 G (-7.3%) | 602 k + 124 k -> 505 k + 97 k | 77.9 -> 56.7 MiB |
| `emit-llvm` (to a file) | 0.623-0.654 s | 0.620-0.645 s | 4.067 G -> 3.957 G (-2.7%) | 2.354 G -> 2.264 G (-3.8%) | 4.126 M + 1.547 M -> 4.029 M + 1.520 M | 165.7 -> 144.5 MiB |
| `build --no-opt`, no-op | 0.891-0.909 s | 0.850-0.853 s | 7.303 G -> 6.872 G (-5.9%) | 3.345 G -> 3.112 G (-7.0%) | 4.500 M + 1.609 M -> 4.422 M + 1.582 M | 218.2 -> 201.9 MiB |
| `build`, no-op | 0.894-0.915 s | 0.863-0.883 s | 7.347 G -> 6.903 G (-6.0%) | 3.352 G -> 3.136 G (-6.4%) | the same | the same |

So on a local disk the gain is 3 to 6% of a no-op build and of `check`, and nothing that a
wall clock shows for `emit-llvm`. A cold build of eiderc there is 2.0 s at -O0 and 7.1 s at -O2,
and a rebuild after an edit to one module 0.90-0.93 s at -O0 and 1.12-1.14 s at -O2 (one run
each): since the units ("C8.27"), nearly all of a rebuild is the compiler's own work, not clang's.

The same on a network file system (the checkout and the cache on 9p, where a `stat` is a round
trip of ~0.5 ms; a container's bind mount or a WSL drive behave alike) is where the larger
change is: loading asked for the canonical path of the imported file at every `import`
statement, 487 `realpath` calls (242 ms) for the compiler's 59 modules, 168 of them for the
directory `compiler`; now once per path, 59 calls (41 ms; `resolve.canon_of`).

| on 9p | before | after |
|---|---|---|
| `check compiler/main.ei` | 0.640-0.726 s | 0.448-0.449 s |
| `emit-llvm compiler/main.ei` | 0.912-0.931 s | 0.717-0.718 s |
| `scripts/build-bench.sh`, release: cold / no-op / edit diag.ei / edit proc.ei | 9.96 / 1.57 / 2.40 / 2.37 s | 9.75 / 1.13 / 1.99 / 2.01 s |
| `scripts/build-bench.sh`, debug: the same | 5.09 / 1.55 / 2.40 / 2.40 s | 4.65 / 1.09 / 1.96 / 1.98 s |

(build-bench: one run each, the no-op the median of 3; 71 units compiled cold, 1 after each edit.)

**With the program manifest, 2026-12-09** ("C8.118: the program manifest"; the same machine and
day). A build of a program that did not change no longer loads, checks or emits it. Medians of
11 runs, two rounds each (three on 9p), the three compilers run in turn within a round; `before`
is the compiler of the tables above, `off` this compiler with `EIDER_MANIFEST=0`. "Local": the
tree, the compilers and the cache on ext4. "9p": all three on the 9p checkout.

| no-op | local: before | local: manifest | local: off | 9p: before | 9p: manifest | 9p: off |
|---|---|---|---|---|---|---|
| `build compiler/main.ei` | 0.856-0.897 s | 0.076-0.077 s | 0.868-0.886 s | 1.127-1.185 s | 0.215-0.234 s | 1.155-1.177 s |
| `build --no-opt compiler/main.ei` | 0.848-0.881 s | 0.062-0.063 s | 0.891-0.905 s | 1.126-1.146 s | 0.214-0.225 s | 1.146-1.204 s |
| `run compiler/main.ei -- --version` | 0.880-0.894 s | 0.062-0.065 s | 0.889 s | 1.139-1.181 s | 0.186-0.198 s | 1.094-1.270 s |
| `build fib.ei` (5 lines, the prelude) | 0.074-0.077 s | 0.063-0.064 s | 0.077-0.079 s | 0.129-0.143 s | 0.102-0.113 s | 0.132-0.137 s |
| `build --no-opt fib.ei` | 0.060-0.066 s | 0.050-0.051 s | 0.064-0.065 s | 0.110-0.118 s | 0.085-0.091 s | 0.110-0.117 s |
| `run fib.ei` | 0.062-0.064 s | 0.047-0.048 s | 0.060-0.064 s | 0.108-0.113 s | 0.082-0.086 s | 0.108-0.114 s |

So a no-op build of eiderc is 11 to 14 times shorter on a local disk and 5 times on 9p, and a
small program's about a fifth shorter. What a hit still does is what the keys need: it hashes its own
binary (2.8 MB, 13 ms) and every source (2.15 MB for the compiler), asks clang for `--version`
and `-dumpmachine` (14 ms each here) and `cc --version` (2 ms), hashes the C core, and copies
the program out of the cache; on 9p the rest is the files' round trips (the two builds of
eiderc differ by 14 ms locally, not looked into). A small program
gains less than its front end took because that front end ran clang `--version` three times
and the hit runs it once, and the hit pays the hash of the compiler's binary instead.

A build that is not a hit pays for the manifest: the same hashes, the record and one more cache
entry. A rebuild after an edit to compiler/diag.ei (`build --no-opt`, local, medians of 9, two
rounds): before 0.918-0.943 s, with the manifest 0.923-0.992 s, off 0.894-0.918 s. The
difference is within what this shared machine moves between rounds; by the parts above it
should be about 30 ms (the binary's hash, the sources' hashes once for the record and up to
once for the comparison, the write): an estimate, not a measurement.

Where a no-op build's CPU time goes now (the profiler's CPU samples at 99 Hz, 20 runs, 1,708
samples; a build with `--profile=cpu`, whose shadow frames cost small functions more than
large ones):

| part | share | |
|---|---|---|
| loading (read, lex, parse, resolve: `resolve.load_from`) | 11% | lex.scan and the parser's node pushes; file access is not CPU time |
| comptime evaluation (`consteval.eval_all`) | 2% | |
| checking (`check.check_all`) | 35% | flat: `check.call_decl` 8% of a `check` by itself, 30% with the arguments it checks; then `check.expr`, `call_in`, `emit` |
| LLVM emission (`llvm.program_prof`) | 27% | the text layer (`w`, `wb`, `wd`, `num`, `cat`, `catb`) is about two fifths of it |
| the cut into units (`llvm_units.split`) | 15% | `refs` and `rename` read every name of the 18.5 MB; `hide` searches it once more |
| unit keys (`build.key`: SHA-256 of every unit's text) | 8% | 18.5 MB hashed by sha256.ei |
| the rest (cache lookups, the link key, starting the program) | 3% | |

What the 2026-10-31 table's hot spots are today, and what was tried:

| Hot spot | State (2026-12-09) |
|---|---|
| `sys.lit` byte by byte | done earlier: `sys.lit` is `s.bytes()`, one allocation and one copy. What remains is that temporary itself: `llvm.w` makes a `List[u8]` of each literal to append it (1.26 M allocations of the 5.5 M, 47 MiB), because nothing appends a `str` to a `List[u8]` directly. That needs a builtin (`xs.extend_str(s)`, or lowering `xs.extend(s.bytes())` without the temporary), which changes the IR of every program that uses it: a language change, not a patch |
| the allocator altogether | an upper bound, measured: with an allocator that only bumps a pointer and never frees (`LD_PRELOAD`), `emit-llvm` takes 7% less user time (0.504 -> 0.467 s) and `check` none. Removing every allocation could save no more |
| buffers that grow by doubling (`parse.add`, `lex.scan`, the output) | not a cost: the runtime grows a List with `realloc`, which for a large block is `mremap`, with no copy; the profiler's `grow` bytes are sizes asked for, not bytes copied. Tried: the lexer's tokens reserved from the source size (`List.filled` then `truncate(0)`, the only way to reserve today): instructions +0.1%, cycles within the noise. Dropped |
| `.copy()` in the lexer and parser | not a cost: they copy a `usize` or the lexer's 16-byte position (`let start = l.copy()`), which is a move of two registers; the count is the profiler's event, not work. Left |
| `bytes.from_u64` in the output | done earlier: `llvm.wd` writes a number in place |
| peak heap | 112 MiB, unchanged (the ASTs, tokens and IR of 59 modules, all live to the end); an `emit-llvm` has 36 k page faults and 0.1 s of system time, which is those and its writes |

The changes that did help are in "C8.117"; none of them changes what the compiler emits.

Core objects and the binary cache (C7, "C7: driver"), measured 2026-10-30 on
`tests/run/adt.ei` (84 lines; 16 cores, gcc; each the median of 4 runs, wall clock):

| | `eiderc build` (-O2) | `eiderc run` (-O0) |
|---|---|---|
| before (core sources compiled into every program; = `EIDER_CACHE=off` now) | 0.31 s | 0.14 s |
| after, first ever (empty cache: also compiles and caches the core) | 0.34 s | 0.16 s |
| after, program changed (core objects cached, program not) | 0.07 s | 0.06 s |
| after, program unchanged (binary cache hit: no cc) | 0.01 s | 0.01 s |

So the core was ~80% of a small build; with it cached, a small program's edit-and-build
loop takes ~0.06 s. A hit costs one `cc --version` (part of the key) and hashing the generated C
and the core sources (sha256.ei at -O2: ~40 ms per MB; a small program's C is ~100 KB).

### Constraints to keep now (cheap today, expensive to retrofit)

1. **Stable C names** (done in C5 lowering). Generated names must depend only on what they
   name (module identity, symbol, and for instances the type arguments), never on arena
   indexes or declaration order, or editing one module renames symbols everywhere: that
   defeats per-module caching, parallel translation units and readable diffs of generated
   C, and makes the self-host fixed point fragile. See "C5: lowering", "Stable names"; the
   clash check stays.
2. **Deterministic output** (done; tested by "determinism" in test-compiler.sh). Same
   input, byte-identical C (no hash-map iteration order, no temp paths or timestamps in the
   C). Needed for caching and the fixed point.
3. **Per-module boundaries in lowering** (done). Each module's functions are emitted as a
   unit, per-type glue and generic instances in one place keyed by stable name, so the
   output can later be split into one C file per module (plus one for shared glue) compiled
   in parallel. Don't let lowering interleave modules arbitrarily. (Type definitions are one
   shared section too.)
4. **The IR stays the only input to lowering**, so a second back end (a fast non-C debug
   path) can be added without touching check.

### Optimisations to do later (no architectural impact)

| What | Expected effect |
|---|---|
| ✅ (C7) Build `core/eider_rt.c` and `core/eider_core.c` once per (CC, flags) and link the cached objects | measured above: build 0.31 s -> 0.07 s, run 0.14 s -> 0.06 s |
| ✅ (C7) Binary cache keyed on (generated C, CC, flags, core objects), controlled by `EIDER_CACHE` | unchanged programs skip gcc: 0.01 s |
| Smaller C: declare temporaries in the narrowest scope that still avoids `-Wmaybe-uninitialized`; share glue between identical layouts (only used glue is emitted since C5); eiderc's own C is 74k lines | the first half went with the C backend (#128): in LLVM IR a local is an `alloca` in the entry block or, when it is a scalar defined once, a register (`E.ssa`), and scope costs nothing. Glue is still one set per type (`gneed` keys it by type id), not per layout; for eiderc all glue is 4.6% of the IR (0.85 of 18.5 MB: 347 `drop_`, 244 `clone_`, 140 `uniq_`, 126 `push_`), so sharing it could save less than that. Not done |
| ✅ (C8.27) One unit per module, compiled in parallel: LLVM units, one per module with functions, 16 shards of generic instances and the glue; `-j`, `EIDER_JOBS` | measured in "C8.27": a release build of eiderc after an edit 29 s -> 1.6-7.3 s on 16 cores; on 4 cores (2026-12-09) cold 7.1 s, after an edit 1.1 s |
| -O0 for the edit/run loop by default (already), -O2 only for `build` | 4x faster gcc on large programs |
| Incremental front end: cache per-module check results keyed by source hash and the interfaces of imports | the first step is built: ✅ (C8.118) a whole-program manifest, so a build of an unchanged program runs no front end (eiderc itself, `build --no-opt`, local disk: 0.85-0.88 s -> 0.06 s; on 9p 1.13 s -> 0.22 s). The rest is not. Measured in "C8.27" ("The front-end cache"): a parse cache would be slower than parsing; per-module lowering by interface hashes is the design kept. What each would take and could save: "The incremental front end" below |
| A direct debug back end (no C compiler in the loop) | edit/run latency independent of gcc |

### The incremental front end: what it would take, what it could save

Step 1 below is built ("C8.118: the program manifest", measured there and above); steps 2 and 3
are not (2026-12-09). The bound first, from the table above: a no-op build of eiderc is
0.85 s on a local disk, all of it the compiler's own work, and a rebuild after an edit 0.9 s
at -O0. Of that CPU time loading is 11%, comptime evaluation 2% and checking 35%: caching
*check results* per module, as issue #8 words it, can save at most the 35% (0.3 s of 0.85 s
for 48k lines), and only for the modules whose key still holds; with loading, 48%. Emission
(27%), the cut into units (15%) and the unit keys (8%) are untouched by it, and together they
are as large. So the three steps, cheapest first:

1. **The whole-program manifest** (built: "C8.118"; "C8.27", "The front-end cache", item 1): on a no-op, skip
   everything. Saves ~0.8 s of the 0.85 s. It takes: every file access of loading through
   `resolve.Files` (reads do already; `fs.exists` of each `eider.toml` and `eider.lock` probe,
   `canonical`, the prelude, `comptime embed` and `embed_dir` in consteval.ei do not), so the
   manifest can record each file's SHA-256 and each probe that found nothing; the environment
   resolve and the driver read (`EIDER_ROOT`, `EIDER_HOME`, the target, the flags) in the key;
   the eiderc binary's identity; and a place in build.ei for it beside the link cache
   (`manifest/<key>` -> the link key). For eiderc that is 64 files opened and 59 canonical
   paths to check again: SHA-256 of 2.15 MB, or `stat` only (size and mtime) with the hash as
   the fallback.
   The risk is a stale hit: a probe not recorded is a build that does not see a new file. It
   needs a test per kind of probe (a new `eider.toml` above a module, a module that now shadows
   another, a changed embedded file, a changed lock). No language change and no change to
   what a build produces; the work is mostly those tests.
2. **Unit texts by interface hash** (item 2 there): skip emission, the cut and the hashing for a
   module whose source and whose imports' interfaces are unchanged; checking stays
   whole-program. Saves up to the 50% that is emission, cut and keys, less the module edited
   and the units that name what changed. It takes: the interface hash (public types with their
   layouts, signatures with capabilities, traits and impls, constants, the source of public
   generic templates, and the interface hashes of what those mention), emission per unit
   instead of per program followed by a cut (today `llvm.program` emits everything and
   `llvm_units.split` sorts it out, renumbering types and constants per unit: the cut would
   become the emitter's own bookkeeping), and type ids that do not depend on the rest of the
   program in what a unit's text is made from. The generic instance shards and the glue unit
   depend on every module that instantiates into them, so their key is the set of instances,
   not a module's source.
3. **Check results by interface hash** (the criterion as written): skip checking a module.
   It takes everything of step 2, and besides: the checker run per module against its imports'
   interfaces instead of once over the program (today `check.run` registers every type, impl
   and function of the program, then checks bodies in program order, instantiating generics
   into one program-wide table), diagnostics stored with the result and replayed in the whole
   program's order, the typed IR in a form that is cheaper to read than to make (the decode
   measured in "C8.27" was 2.2 to 2.4 times slower than parsing; the IR would need a compact
   layout read with one copy), and the whole-program checks (coherence, reachability lints,
   capabilities per package) kept apart from the per-module ones. That is a rewrite of the
   checker's driver and a new on-disk format, for at most the 35%: not a patch.

The order of value is the order above: step 1 removes a no-op build, step 2 removes the larger
half of an edit's rebuild and is the precondition of step 3, and step 3 is the costliest for
the smallest part. Until the front end is the complaint (a program several times eiderc's
size), the cheaper work is in the parts measured above: the cut into units reads the IR three
times (`refs`, `rename`, `hide`) and could be done while emitting, and the unit keys are 8% of
a no-op.

## C8 plan: the backlog

The services roadmap (P0: a first JSON/HTTP service, P1: production RPC and OpenAPI) that
follows these waves is in docs/design/roadmap.md.

Goal: the easiest, most secure and most performant language for systems, services and general
development (docs/design/memory-model.md is the charter for the memory model). Work runs in
waves. Within a wave, items touch different files and run in parallel; a wave starts when the
previous one is merged, the seed regenerated and `scripts/verify.sh` is ALL GREEN.

Rules for every item: diagnostics keep the first-error contract; oracle changes only through
reviewed `BLESS=1` runs with the diff explained; no item commits `seed/eiderc.c` (the seed is
regenerated once per wave after the merge); `compiler/` uses a new feature only after the
seed that supports it is committed; each item adds compile-fail and run tests, a docs section,
and leaves the analyzer building.

| Wave | Item | Scope | Depends on |
|---|---|---|---|
| 1 | **8.1 Copy-on-write** | heap types share buffers with a refcount, copy on first write; non-atomic counts, values made unique before they cross threads; drops once at the last holder; quadratic `String` append fixed (capacity) | — |
| 1 | **8.2 Small language gaps** | bitwise operators `& \| ^ << >> ~` (checked shifts); `String`/`str` byte access, slicing, building from bytes; `()` values (`Ok(())`); `main` returning an exit code; `impl` on built-in types | — |
| 1 | **8.3 Package-qualified modules** (done: "C8.3: packages and modules"; package imports in compiler/, std/, packages/ after the next seed) | module identity = (package, path) instead of file stem (no more E0808 for two packages' `util.ei`); bare `import "json"` resolved through `eider.lock`; the `deps/` link farm retired | — |
| 2 | **8.4 Operation traits** (done: "C8.4: operation traits") | `Copy`, `Eq`, `Ord`, `Hash`, `Show`, `Iter`, `Drop` in the core prelude; automatic derive; orphan rule; generic bounds with suggested fixes; Map keys any `Hash + Eq`; `for` over any `Iter` | 8.1, 8.2 |
| 2 | **8.5 Capability encapsulation** (done: "C8.5: capabilities per package"; `uses ffi` removed from the repository after the next seed) | `ffi` becomes a property of a package (granted in eider.toml); std callers stop writing `uses ffi`; the compiler reports each package's real capability use and eider-pkg checks grants from that instead of scanning text | 8.3 |
| 3 | **8.6 References by default** (done but for C pointer variables: "C8.6: references by default"; `var` removed in 0.7.5) | `let` binds a read-only reference to a place, `let mut` a mutable alias, fresh values are owned; `.copy()`; pattern bindings the same; the protection rule (no invalidating write while a reference is alive) with fixes; references are C pointers; `var` deprecated with a mechanical fix | 8.1, 8.4 |
| 3 | **8.7 `Ref[T]`** (done: "C8.7: `Ref[T]`") | shared mutable handle with scoped `read`/`update`, run-time conflict check, not sendable | 8.4 |
| 4 | **8.8 Closures by reference** | non-escaping closures capture by reference | 8.6 |
| 4 | **8.9 Std on the new base** | std speaks `String`, uses traits and references; `List[u8]` workarounds and `sys.lit` byte loops go | 8.2, 8.4, 8.5, 8.6 |
| 4 | **8.10 Parity quirks** | fix each item in "C8 candidates" deliberately (wasm loader bugs, checker quirks), re-blessing the oracle per item | — |
| 5 | **8.11 Comptime interpreter** (#7; done: "C8.11: the comptime interpreter") | evaluate `comptime` by interpreting the IR: no C compiler at compile time, no capabilities by construction | — |
| 5 | **8.12 Performance** | smaller generated C, one C file per module compiled in parallel, incremental front end keyed by module hash | 8.3 |
| 5 | **8.13 Tooling** | `eiderc fmt` (formatter); analyzer: rename, workspace symbols, signature help, inlay hints, formatting; tree-sitter grammar generated from the compiler grammar | 8.9 |
| 5 | **8.14 Package manager on bare imports** (#10; done: no link farm, grants from `eiderc caps` through a probe package that imports by name, registry design in docs/design/registry.md) | eider-pkg reworked for 8.3/8.5 (no link farm, compiler-reported grants), registry design | 8.3, 8.5 |
| later | 8.15 Projections, lints (`take`/`replace` done: "C8.15: take and replace") | std accessors returning references; lints for real copies at escapes and `Ref` cycles | 8.6, 8.7 |
| 4 | **8.16 Seed bugs from std** (done: "C8.16: the seed bugs std found") | the four bugs of docs/std.md "Compiler bugs found": `()` in a generic match arm, a type name in a generic signature matching any type, traps naming the entry file, derived Show printing C names | — |
| 4 | **8.17 String escapes** (done: "C8.17: string escapes") | `\r`, `\0` (refused), `\xNN`, `\u{...}`, adjacent literals | — |
| 4 | **8.18 Type aliases** (done: "C8.18: type aliases") | `type Handler = fn(Request) -> Response`, generic aliases, `pub` across modules | — |
| 4 | **8.19 Calling a fn field** (done: "C8.19: calling a function stored in a field") | `self.handler(req)`, with the rule for a clash with a method | — |
| 4 | **8.20 Iterating a Map** (done: "C8.20: iterating a Map") | `for (k, v) in m`, `m.keys()`, `m.values()` in slot order | 8.4 |
| 4 | **8.21 Error conversion for `?`** (P0.6; "C8.21: error conversion for `?`") | `From[E]` in the prelude; `?` converts `Err(e)` through an impl | 8.4 |
| 4 | **8.22 `while let`, labeled loops** (done: "C8.22: `while let` and labeled loops") | `while let p = e`, `outer: for`, `break outer`, `continue outer` | — |
| 5 | **8.23 `Default`** (done: "C8.23: `Default`") | the eighth operation trait: derived for records, built in for scalars, text, containers and Option; `T.default()`; `take()` for every `T: Default` | 8.4, 8.15 |
| 5 | **8.24 `Error` and context** (P0.6; done: "C8.24: `Error`, `Failure` and context (std/error)") | `error.Error` (message, source), `error.Failure` (a chain), `.context`/`.with_context` on Result and Option, `?` into a Failure through `From` | 8.21 |
| 5 | **8.25 Method chains across lines** (N13; done: "C8.25: method chains across lines") | a line starting with `.` continues the expression before it | — |
| 5 | **8.26 Dotted imports** (#91; done: "C8.26: dotted imports"; compiler/, std/{bytes,fs,io,env,proc} and core/{sys,version} migrated after the next seed, #95) | `import core.sys`, groups `std.{bytes, fs}`, `as`, `import json.stream`, own modules as `pkg.module`, siblings by name outside packages, the lazily loaded `import std` namespace; E0812, E0813; the quoted form deprecated silently with `eiderc migrate-imports` fixes | 8.3 |

## C8.3: packages and modules

Backlog item 8.3 (wave 1): module identity is (package, path) instead of the file stem, a
package is imported by name through `eider.lock`, and the `deps/` link farm is gone. Code:
`resolve.ei` (loading, identity, module names), `lock.ei` (eider.toml and eider.lock as the
compiler reads them), `diag.demangle`; eider-pkg in `packages/pkg`.

**Packages.** A file's package is the nearest `eider.toml` above its canonical path (symlinks
resolved); its `[package] name` names it. A file with no `eider.toml` above it is in no
package. The toolchain's `core/` and `std/` are the packages `core` and `std` (each has an
`eider.toml`); the names are reserved (eider-pkg rejects a package or a dependency called
either).

**Module identity** is (package, the file's path inside the package without its
extension): `compiler/lex.ei` is (eiderc, lex), `packages/json/json.ei` (json, json). A file in
no package keeps the identity it always had, its canonical path, and two such files with one
stem still clash (E0808), so every existing program means what it meant. Two different files
with one identity are E0808 too: outside packages, the same stem (message unchanged, new
help: "rename one of the files, or put them in packages"); inside packages, two copies of one
package loaded from different directories ("two different copies of package `base` have
module `base` (A and B)"), which only a path import of a second copy can cause, since a
program locates each package once, through one eider.lock. Two packages may each have a
`util.ei`; a package and a file in no package may share a stem.

**Module names, C names.** A module's items are keyed by its *module name*, the prefix the
checker spells into every name (`<module name>__Name`) and lowering into every C name
(`t_`, `f_`, ...; "C4: lowering"). Outside packages it is the stem (so the C for every
existing test is unchanged); inside a package it is `<stem>__0<package>`, or
`<stem>__0<package>_s<path>` when the path is not just the stem (a directory, or bytes that
are not identifier bytes): `lex__0eiderc`, `util__0shapes_ssrc_sutil`. The package and path
are escaped (letters and digits as is, `_` `_u`, `/` `_s`, `-` `_d`, `.` `_p`, others `_x`
and two hex digits), so module names are identifier bytes, contain no `__` after the
marker, and decode back to (package, path): distinct identities give distinct C names.
They depend only on the package's name and the path inside it, never on where the package
sits on disk, so the C is byte-identical from another checkout (test-compiler.sh,
"packages"). What users see shows the stem only: `diag.demangle` drops `__0...` (messages
say `util.Point`, as before), and so does `resolve.shown` where text reaches a program or a C
interface (the variant names a program prints, `geo__South`; `export fn` symbols,
`eider_units__twice`; header record names). A known corner: a file in no package whose name
contains `__0` displays oddly.

**Imports.** (This is the quoted form, deprecated silently since "C8.26: dotted imports",
which maps `import a.b.c` onto the package imports below.) An import string is a *path
import* if it contains a `.` or starts with `/`
(`"util.ei"`, `"../lib/geo.ei"`, `"lib/broken_mod.txt"`): a file relative to the importing
file, as before. Otherwise it is a *package import*: `"<package>"` or
`"<package>/<path>"`, the package name lowercase letters, digits and `_` starting with a
letter, the path one or more non-empty segments. (So a path import without its extension,
`"lib/geometry"`, which nothing in the repository used, is now a package import.)

- `"std/fs"`, `"core/sys"`: the toolchain's, `<toolchain root>/std/fs.ei` (the root that holds
  the prelude, resolve.ei `toolchain_root`), from any file. `"std"` alone is E0809 (no entry).
- `"json"`: package json's entry module (`entry` in its eider.toml, default `json.ei`);
  `"json/a/b"`: its file `a/b.ei`. Allowed when json is the importing file's own package or a
  direct dependency of it (`[deps.json]` in its eider.toml). Anything else is **E0809**
  ("package `util` is not a dependency of `app` (<dir>/eider.toml)", help: `eider-pkg add util
  --path <dir>` or `--git <url> --version <v>`), also for a file in no package and for a
  malformed import (`"Geo"`, `"geo//util"`).
- The default alias is the last segment: `json`, `util` for `"json/util"`, `fs` for `"std/fs"`.
- A dependency's directory comes from **eider.lock**: the lock of the program's root package
  (the entry file's; when the entry file is in no package, the importing package's own). A
  `path+<dir>` source is `<dir>` relative to the lock; a `toolchain+<dir>` source is `<dir>` below the toolchain root (`packages/crypto`, decision C898); a `git+` source is `.vendor/<name>`
  beside the lock when that directory exists, else the store's `$EIDER_HOME/pkg/<name>-<the
  first 16 hex digits of the locked content hash>` (`EIDER_HOME` defaults to `~/.eider`):
  exactly where `eider-pkg fetch` and `eider-pkg vendor` put it. No lock, no entry for the
  package, a directory that doesn't exist, or an eider.toml or eider.lock that doesn't parse
  is **E0810**, with the fix `run eider-pkg fetch in <dir>`. No other directory is looked
  at (C400). The compiler does not re-hash
  store directories: eider-pkg checks the hash whenever it fetches.
- The toolchain series (C220, docs/site/tooling/releases.md). `eider = "0.1"` under
  [package] names the toolchain MAJOR.MINOR a package needs (lock.ei `Manifest.eider`).
  resolve.ei `check_series` compares it with core/version.ei's `SERIES` (the compiler's
  own, from when it was built) once per package: another value, or one that isn't a
  MAJOR.MINOR, is **E0811**, at 1:1 of the entry file for the entry file's package and at
  the first import that loads a module of any other package; absent, nothing is checked.
  `eiderc --version` (and `eiderc version`) prints `eiderc <core/version.ei VERSION>`; that
  file is the Eider copy of VERSION (scripts/version.sh check), so the seed embeds the
  version and a bump is a source change plus a seed regeneration.
- So visibility is per package: app sees its dependencies, each dependency sees its own
  (from its own eider.toml, read in the store or .vendor copy), and the lock, written for the
  whole graph by `eider-pkg fetch`, says where each one is.
- A module's `path` (Diag.file, ide Span.file) is the package's directory joined with the
  module's path: absolute for a package import, since the directory comes from canonical
  paths and the lock. Relative imports inside a package go on from there.
- The old link-farm spelling `import "deps/json/json.ei"` is a path import that now fails with
  E0804; when the path has a `deps/` segment the help says to import the package by name.

`lock.ei` is the compiler's own reader (the compiler depends only on core and std, LAYERS.md):
the TOML subset eider-toml's flattened reader (`toml.parse`) takes, flattened the same way,
keeping what the compiler needs (the package name, entry and dependency names; per lock entry
the name, path or git source and hash). eider-pkg and the `eider` launcher read
eider.toml, eider.lock, audits.toml and config.toml as typed records
(`@[derive(Deserialize)]`) through eider-toml's document tree (`toml.doc`, #174), and report
each error at the line the document records for the value (`doc.line`). The document parser
takes all of TOML 1.0 and this reader does not, and a manifest this reader cannot read is
skipped where nothing is imported through it (its `eider` and `sandbox` are then not seen),
so eider-pkg and the launcher first hold eider.toml to this subset (packages/pkg/manifest.ei
`in_subset`: the flattened reader's own error for what is outside it). That check goes when
this reader is replaced, which waits for the seed to know package imports (LAYERS.md).

**eider-pkg.** `fetch` (and `add`, `remove`, `update`, `vendor`) resolves and writes
eider.lock and fills the store or .vendor/; it no longer makes `deps/` (compatibility: a
`deps/` holding the `.all` directory an earlier eider-pkg made is removed). `init` writes a
program that imports `"core/sys"` and `"std/io"`, and no `.gitignore`. The lock format is
unchanged. `scripts/bootstrap-deps.sh` is retired (a no-op that removes old links; nothing
calls it).

**Migration, staged.** compiler/ must build with the current seed, which knows only path
imports, and so must std/ and core/ (which compiler/ imports) and everything verify.sh builds
with the seed (packages/, eider-pkg, the tests). So:

1. Now (this item): nothing in the repository needs `deps/`. compiler/ imports
   `../core/sys.ei` and `../std/fs.ei`, packages/ import `../../std/fs.ei` and each other as
   `../toml/toml.ei`, std/ already imported `../core/sys.ei`: path imports, which every
   compiler understands, and module identity comes from the packages either way.
   packages/pkg declares its dependencies with the grants their tests need and has a
   committed eider.lock (path sources, so it is the same on every machine). Package imports
   are used where only the new compiler builds: compiler/tests/pkgs, tests/pkg/run.sh (which
   builds its programs with `target/eiderc-next`, or `EIDERC`), and eider-analyzer.
2. After the next seed: `scripts/migrate-imports.sh compiler std core packages tests` rewrites
   every path import that crosses into another package (core and std, or a declared
   dependency) into a package import, keeping aliases (`as <old alias>` where the default
   would change); imports within a package stay relative. test-compiler.sh ("migration")
   already runs it on a copy of core, std, packages and compiler and holds the result to
   checking and to the package tests, so stage 2 is the mechanical rewrite plus a BLESS for
   the tests whose diagnostics quote an import line, and the new codes' cases join
   tests/checks (until then they are in compiler/tests/check, which only the new compiler
   runs: the seed would report E0804 for them).

**Tests.** compiler/tests/pkgs: app, geo, shapes and base packages with eider.lock, a
vendored git package (`.vendor/`) and one in a store (`home/`), in `// pkgtest: run|check|ide` files with
hand-checked `X.out`: three `util` modules in one program, a chain (app -> geo -> base),
an entry that isn't `<name>.ei`, self-import by package name, std and core, then the errors:
an undeclared package, an indirect one, one missing from eider.lock, a locked directory that
is gone, no eider.lock, malformed imports, two copies of a package, and a file in no package;
plus the same C from a copy of the layout at another path. compiler/tests/check/fail has
E0809 and E0810 cases, compiler/tests/unit/lock.ei the reader; compiler/tests/pkgs/series
and seriesbad E0811 at 1:1 (another MAJOR.MINOR, a full version), app and geo a matching
`eider`, tests/checks/fail/e0811_toolchain_series.ei E0811 at an import. tests/pkg/run.sh builds and
runs its projects through eider.lock: no `deps/` after fetch, the locked git packages in the
store, an indirect or undeclared or removed dependency is E0809, one added by hand before a
fetch E0810, a run from .vendor/ with the store deleted, and `core`/`std` refused as names.

**IDE.** ide.analyze is unchanged in shape: Span.file is a module's path as above (absolute
for package imports), files are told apart by canonical path as before, and module refs come
from `Module.aliases` (one per import, also for one that failed). eider-analyzer imports the
compiler as `"eiderc/ide"` (a path dependency on compiler/) and json as `"json"`, finds them
through its eider.lock, and builds with a compiler that knows package imports.

## C8.1: copy-on-write

`String`, `List[T]`, `Map[K, V]` and `Box[T]` share their heap buffer between copies
(docs/design/memory-model.md, "Copy-on-write values"). Semantics are unchanged: values are
still values, and every test and oracle file behaves byte for byte as before. The checker
already decided every clone, move and drop (ir.ei, "Ownership"); only what they cost changed.

- **Layout.** The core's shared buffer (core/RUNTIME.md, "Shared buffers"): a 16-byte header
  `{ uint64_t n; uint64_t unused; }` (the count of holders) before the data, and values point
  at the data, so a NULL pointer is the empty buffer. The value layouts are the same as before
  except String, which gains a capacity: `ei_String { char *p; uint64_t len, cap; }`. The
  buffers are the String bytes, a List's `d`, a Box's `p`, and a Map's three arrays, counted
  together on the slot states `s` (the keys and values are freed with it).
- **Clone, drop, write.** A clone (S_CLONE, and so every copy inside a record, enum, tuple,
  array, closure environment) is `ei_buf_inc` / `ei_share_String`: O(1). A drop is
  `ei_buf_dec`; the last holder drops the elements once and frees. A write makes the buffer
  its own first: `uniq_<T>` (List, Map, Box; generated, since copying the elements is per
  type) and `ei_str_unique` copy only when the count is above one, cloning the elements, so
  they in turn share their own buffers, and let go of the shared one. Lowering calls it
  (`uniqs`) for every List and Box on the path to a place that a statement stores to, drops,
  moves out of, passes `inout` (S_CALL/S_CALLV place arguments) or hands to a mutating
  builtin (push, pop, clear, insert, remove, push_str, append), outermost first and after the
  bounds checks: `a.items[i].tags[j] = s` makes `a.items`, then `a.items[i].tags`, unique. The
  place itself is made unique by whatever changes it: `push_`, `ins_`, `rem_` glue,
  `ei_str_cat`, inline `pop`, or the callee's own writes through its `inout` pointer (`clear`
  is a drop, so it needs nothing). Borrows (S_READ) stay bitwise copies; they stay valid
  because a write never frees a buffer another holder still counts, and the checker already
  keeps a place unchanged while a borrow of it is used.
- **Growth.** Every growth is amortised through the core's checked `ei_grow_cap`: String
  appends double the capacity (at least 15 bytes; in place when the buffer is its own and has
  room), which fixes the quadratic `push_str`; List push (doubling from 4, `ei_buf_grow` =
  realloc) and Map rehash (powers of two from 8, so probing is unchanged) as before, now with
  overflow checks. All sizes go through `ei_buf_alloc`/`ei_alloc_n`.
- **Threads: counts are not atomic.** A buffer is reachable from one thread at a time: before
  a value can be seen by another thread, `own_<T>` glue makes every buffer it reaches its own
  (uniq at every level; handles are skipped, since `ei_rc` is atomic and their contents are
  behind their own locks). That is done to `spawn`'s closure (a fn value gained a fifth member,
  `own`, the environment's `eown_<f>`, which owns the captures), the values given to
  `Mutex.new`, `Mutex.set` and `Chan.send`, the result of a `Mutex.update` closure (under the
  lock: it may share with the old value or with the closure's captures), and the copies
  `Mutex.get` hands out (cloned and owned under the lock). `Task.join` may run on several
  threads at once, so a Task whose result owns heap data has a lock of its own (`mu`) and
  each join clones and owns its copy under it. The old value a Mutex replaces then shares
  nothing with the new one, and is dropped after the unlock, as before. (A record with its own
  Drop gets a buffer of its own too, but stays one value: "C8.126".)

  Why not atomic counts: they need nothing at the crossings, but every clone and drop pays an
  atomic read-modify-write, while crossings are rare and already copied (deeply) before C8.1.
  Measured with the same compiler and the counts made atomic (`__atomic_fetch_add`/
  `__atomic_sub_fetch` in the header; not committed): eiderc's own `emit-c` 149 ms vs 144 ms
  (+3.5%), the benchmarks below unchanged within noise. Making values unique costs only at the
  crossings, where the old deep copies were.
- **Old generated code.** `ei_clone_String` stays a copy with a buffer of its own and the
  copy-on-write glue is all generated, so a program generated by an eiderc from before C8.1
  (the seed until it is regenerated) never shares a buffer and stays correct against this
  core, threads included.
- **Tests.** `compiler/tests/run/cow` (hand-written expected output, also produced by the
  pre-C8.1 compiler): copies of Strings, Lists, Maps, Boxes, records, tuples, Options and
  closure captures changed on either side; a List of Strings shared then one element changed
  in place and replaced; Lists of Lists changed two levels down; a record changed through
  `inout`; Map values replaced, inserted and removed in a copy; pop, clear and push on copies;
  self-append of a shared String; a 20,000-byte String built by appends.
  `compiler/tests/run/cow_threads`: 8 threads capturing one shared List of Strings and changing
  their copies; a Mutex of a List of Strings with `get`/`update`/`set` from 8 threads, with
  update results shared with captures; 4 producers sending values they keep changing; one
  Task joined from 8 threads at once. In the suite (gcc and clang, -O2): 45/45 run tests,
  159/159 sanitizer runs (UBSan, ASan, TSan), 53/53 leak-free. `cow_threads` also ran 20 times
  each under gcc TSan, clang TSan, clang ASan+UBSan, UBSan (trap) and the allocation counter
  with no report, and with the `own_` calls deleted from its C TSan reports races on the
  counts at once (`ei_buf_dec`), so the test does catch a missing crossing. tests/core: the
  buffer primitives, `ei_grow_cap` limits and traps, sharing and unsharing of Strings, and
  100,000 one-byte appends moving the text fewer than 20 times.
- **Benchmarks** (`sh scripts/bench.sh target/eiderc-before:target/before target/eiderc-cow`,
  2026-10-30, 16 cores, gcc -O2, median of 5 runs, wall time; before = eiderc and core at
  a9d1d77, after = eiderc built by itself with C8.1; `tests/bench/`):

  | Benchmark | Before | After |
  |---|---|---|
  | `list_copies`: 3,000 copies of a List of 3,000 Strings, every 500th changed | 691 ms | 3 ms |
  | `state`: a record of a Map (2,000 Strings) and Lists threaded through 20,000 calls by value, 200 snapshots kept | 3,269 ms | 4 ms |
  | `str_append`: a String built by 200,000 `push_str` (was quadratic) | 3,889 ms | 4 ms |
  | eiderc `emit-c compiler/main.ei` (16.6k lines of Eider) | 212 ms | 144 ms |

  The generated C for eiderc grew from 104,523 to 105,023 lines (the `uniq_`/`own_` glue
  and the calls before writes).

## C8.2: small language gaps

Wave 1, item 8.2: five small features the rest of the backlog (std on `String`, traits, the
`sha256` copy) needs. `compiler/` doesn't use any of them until a seed that has them is
committed. Tests: `compiler/tests/run/{bitwise,traps_bits,text_bytes,text_cow,trap_text,trap_push_byte,units,impl_builtin,main_*}.ei`, `compiler/tests/wasm/bits.ei`, the `bitwise` lex/parse/IR goldens, `tests/checks` cases for each new code,
compile-fail cases `e0002_*`, `e0505_*`, `e0506_*`, `e0116_*`, `e0111_main_*` and the new
E0401/E0115/E0303/E0405 cases in `compiler/tests/check/fail`, `c8_*_ok.ei` in
`compiler/tests/check/pass`, and `compiler/tests/check/multi/bitwise.ei`.

- **Bitwise operators** `&` `|` `^` `<<` `>>`, unary `~`, and `&=` `|=` `^=` `<<=` `>>=`, on
  every integer type. As with the other operators both operands have one type (no implicit
  widening, so the shift count has the operand's type too: `x << n` with `x: u64` needs
  `n: u64`; E0401 otherwise), and literals take the other operand's type. `& | ^ ~` act on the
  two's-complement bits and never trap. `>>` is arithmetic on signed types (it copies the
  sign bit, so `-7 >> 1 == -4`) and logical on unsigned ones. `<<` drops the bits shifted out
  and doesn't trap on them: it is an operation on bits, not on numbers (use `*` for a checked
  multiplication by a power of two). A shift count that is negative or not below the type's
  width traps (`shift count out of range`, exit 101), and is E0505 when it is a constant
  (also in `<<=`/`>>=`, unlike the `x /= 0` quirk). Constants fold (fold.ei `bitwise`, written
  with arithmetic because the seed has no bitwise operators); the runtime does the rest
  (`ei_band_N` ... `ei_shr_N`, computed on unsigned types so no C shift or conversion is
  undefined or implementation-defined).
- **Precedence.** From loosest: `||`, `&&`, comparisons, `|`, `^`, `&`, shifts, `+ -`,
  `* / %`, `as`, unary `- ! ~`. Those levels are C's and Rust's, but the bitwise operators
  are not *ranked* against comparisons, arithmetic or each other: an operand of `&`, `|`, `^`,
  `<<` or `>>` can't be an unparenthesized operation of another group, and an operand of a
  comparison can't be an unparenthesized `&`, `|` or `^`. Exceptions, where every language
  agrees: a shift may be an operand of `& | ^` (`x >> 4 & 15`), a comparison may compare
  shifts (`1 << n == m`), and chains of one operator (`a | b | c`, `a << 1 << 2`) are
  fine. So C's trap `a & b == c` (C: `a & (b == c)`), Go's `a + b & c` (Go: `a + (b & c)`)
  and `1 << n - 1` are E0002, a syntax error that names both operators and carries a fix
  adding the parentheses the levels above imply (`(a & b) == c`); E0002 is recorded and
  parsing goes on, since the tree is whole. The lexer knows `& ^ ~ << >> &= |= ^= <<= >>=`;
  `&&`, `||` and `|` keep their meaning (`|` starts a closure in an operand position and
  separates patterns in a match arm; as an operator it only appears between operands).
- **Bytes of text.** `String` and `str` both have `len() -> usize` (`len(x)` too),
  `is_empty()`, `byte(i: usize) -> u8` (`index out of bounds` past the end), `slice(a: usize,
  b: usize) -> String` (byte offsets; traps `slice out of bounds` unless `a <= b <= len`, and
  `slice not on a character boundary` if `a` or `b` falls inside a UTF-8 sequence) and
  `bytes() -> List[u8]`; `String` also has `push_byte(b: u8)` and `String.from_bytes(bytes:
  List[u8]) -> Result[String, usize]`. `<`, `<=`, `>` and `>=` compare two Strings or two
  strs by their bytes, which for UTF-8 is Unicode scalar order. **A String is always valid
  UTF-8 and has no NUL byte** (the runtime ends it with one, and `==`, hashing and `print`
  rely on that): `from_bytes` checks the bytes (RFC 3629: no overlong forms, surrogates or
  values past U+10FFFF) and its Err is the offset of the first byte that isn't valid or is
  NUL; `slice` cuts only at character boundaries; `push_byte` appends only ASCII (1 to 127;
  anything else traps `push_byte needs an ASCII byte (1 to 127)`, and is E0506 when it is a
  constant), since a lone byte of a longer sequence would leave the String invalid; longer
  text goes in with `push_str`, `append` or `from_bytes`. `str.slice` returns a `String`, not
  a `str` view: a `str` is a NUL-terminated C string (`const char *`), which has no room for
  a length, so a view could only be a suffix; an owned copy is what both types can give,
  and when references land (8.6) `String.slice` can become a view. On a `str`, `len`, `byte`
  and `slice` find its end first (O(n), `strlen`); convert to a `String` (or take `bytes()`)
  once before a loop over a long `str`. Lowering: builtins B_STR_BYTE, B_STR_SLICE,
  B_STR_BYTES, B_STR_FROM_BYTES, B_STR_PUSH_BYTE (ir.ei, "Bytes of text"), calling
  `ei_str_byte`, `ei_str_slice`, `ei_utf8_check` + `ei_str_from_n` and `ei_str_push_byte`
  (core/RUNTIME.md) and glue `bytes_<List[u8]>` and `utf8_<Result>`.
- **Unit values.** `()` is an expression (the unit value) and a pattern (matching it; it is
  irrefutable), so `Ok(())`, `Some(())`, `Result[(), E]` with `?`, `match r { Ok(()) => ... }`
  and `return ()` (the same as `return`) work. In the tree `()` is an empty ETuple/PTuple.
  The other rules about `()` are unchanged: a `let` can't bind it, a parameter or tuple
  element can't have type `()`.
- **`main`'s result.** `main` takes no parameters and returns `()`, `i32` or `Result[(), E]`
  for any `E` (anything else is E0111, now reported where the signature is resolved). With
  `()` the program exits 0 (as before). An `i32` is the exit code: the generated C `main`
  returns it after the leak check; outside 0..255 it traps `exit code out of range` at
  `main`'s line (exit 101), because the OS keeps only the low byte and 256 would read as
  success. With `Result[(), E]`, `Ok(())` exits 0; an `Err(e)` flushes stdout, prints
  `error: <e>` to stderr when `E` is printable by `print` (an integer, `bool`, `str`, `String`
  or an enum without payloads; its variant name), else `error: main returned Err` (C8.43:
  through `Show` for any type that has it), drops the
  Result, and exits 1. Traps still exit 101 and `eiderc run` passes every exit code on.
- **`impl` on built-in types**: `impl String`, `impl str`, `impl i32` (any integer), `impl
  bool`, `impl[T] List[T]`, `impl Map[K, V]`, `impl Box[T]`, `impl Mutex[T]` and so on, with
  methods, associated functions (`String.make()`, `str.greet()`) and trait impls (`impl Show
  for String`, so a String meets `T: Show`). A method call on a built-in type looks for the
  built-in method first and then for impls; a method or associated function in such an impl
  that has a built-in one's name (`len` on String, `new` on List, `from_bytes` on String) is
  E0116, since it could never be called. Handles (Task, Mutex, Chan) used to ignore impls;
  they now follow the same rule. Before this, `impl String` was accepted but its methods
  were never found (E0115 at the call).
- **Codes**: E0002 (bitwise operators mixed without parentheses, with a fix), E0116 (an impl
  method named like a built-in one), E0505 (a constant shift count out of range), E0506
  (`push_byte` of a constant that isn't ASCII); E0111's message now lists `main`'s results.
- **Syntax changes** (for the tree-sitter grammar): new tokens `&`, `^`, `~`, `<<`, `>>`,
  `&=`, `|=`, `^=`, `<<=`, `>>=`; binary `|` `^` `&` `<<` `>>` at the levels above, between
  comparisons and `+ -`; prefix `~` with `-` and `!`; the compound assignments with the
  others; `()` as an expression and a pattern.

## C8.4: operation traits

Wave 2, item 8.4 (docs/design/memory-model.md, "Operations are traits"): every operation the
language performs on values is a trait of the core prelude, derived when a type's parts have
it, and implementable by the type's own package. Code: check.ei's "Operation traits" and
"Bounds of generic code" sections, lower.ei's "operation traits" glue, ir.Ir.impls. `compiler/`
uses none of it until the next seed.

**The prelude** gains, after Option and Result (so every position tests/oracle records for
prelude items is unchanged):

```eider
type Ordering = | Less | Equal | Greater
trait Copy { fn copy(self) -> Self }
trait Eq { fn eq(self, other: Self) -> bool }
trait Ord { fn compare(self, other: Self) -> Ordering }
trait Hash { fn hash(self) -> u64 }
trait Show { fn show(self, inout out: String) }
trait Iter { fn next(inout self) -> Option[Item] }
trait Drop { fn drop(inout self) }
```

`Ordering`, `Less`, `Equal` and `Greater` are prelude names like `Some`. `Iter`'s `next` returns
`Option[...]` of whatever item type the impl chooses (the language has no associated types;
the item type is read off the impl, and an impl whose `next` returns anything else is E0602).
A trait the entry module defines with one of these names **shadows** it in the program's names
(`trait Show` in compiler/tests/run/generics.ei is that program's own trait, and `impl Show
for bool` implements it); the language goes on using the prelude's, which that program then
can't implement. `Ordering` is resolved when a program first uses it, so a program that
doesn't has the types, and the C, it had before.

**Which types have which trait.** A record, enum, tuple, array, List, Box (and Map, where
noted) has a trait when every part has it ("derived"; no annotation and no opt-out: a type
lacks a trait only when a part does). A record or enum may instead implement one itself,
which replaces the derived one everywhere: in the operator, and inside the derived operations
of every type that contains it (`==` on a `List[Name]` uses Name's own `eq`).

| | Copy | Eq | Ord | Hash | Show | Iter | Drop |
|---|---|---|---|---|---|---|---|
| integers, bool, str, String | yes | yes | yes | yes | yes | | |
| `()` (as a part: `Ok(())`) | yes | yes | yes | yes | yes | | |
| records, enums, tuples, arrays, List, Box | derived | derived | derived | derived | derived | List, arrays | |
| Map[K, V] | derived | K, V | no | no | K, V | | |
| fn values | yes | no | no | no | no | | |
| Mutex[T] | if T | no | no | no | no | | |
| Task, Chan, `!` | no | no | no | no | no | | |
| own impl (records, enums) | any of the seven; Drop for records only | | | | | | |

`Ord` and `Hash` promise `Eq` (an own `Ord` or `Hash` on a type without `Eq` is E0601). Comparing
two `()`s directly stays E0401 ("cannot compare values of type ()").

**The operations.**

- **Copy**: `x.copy()` is a full clone: heap buffers are shared copy-on-write as by every copy,
  a Mutex inside gets a new Mutex holding a copy of the contents (locked while it is read), a
  part with its own `copy` is copied by it, and a record with its own Drop gets a buffer of its
  own. Task and Chan have no Copy, so `.copy()` on them or on anything holding them is E0601
  ("a running thread can't be cloned and a copied queue has no clear meaning; share the
  handle instead"; for a record that holds a Chan, such as one with a `sync.Lock`, the help
  says to build the record again from its parts, which shares the handle on purpose, #214).
  Implicit copies (binding, passing, storing: value semantics) stay the
  copy-on-write share and never run user code.
- **Eq**: `==`, `!=`, `x.eq(y)` and `List.contains`. Derived structurally. **Map equality**:
  two Maps are equal when they have the same keys, each with an equal value; the slots' order
  (which depends on the insertion history) is not part of the value. So Map[K, V] has Eq when V
  has it (K always does).
- **Ord**: `<` `<=` `>` `>=` and `x.compare(y) -> Ordering`. Integers by value, `false < true`,
  str and String by bytes (Unicode scalar order), records and tuples lexicographically by
  field, arrays and Lists lexicographically then by length, Box by contents, enums by variant
  order then payload. Maps have no order. Sorting is ordinary code over `T: Ord`
  (compiler/tests/run/traits_derived.ei sorts Strings, records and enums).
- **Hash**: Map keys are any type with Hash and Eq (E0701 says which part lacks which). The key
  types of before (integers, bool, str, String) hash bit for bit as before (`ei_hash_u64`,
  `ei_hash_str`), so lookups and probing are unchanged; other keys hash by combining their parts'
  hashes (`h = ei_hash_u64(h ^ part)`, from a fixed seed, with the tag for enums and the length
  for Lists). A key type with a part that has its own `==` but a derived hash is E0701 (equal
  keys must hash alike). `x.hash() -> u64`. Maps have no hash.
- **Show**: `fn show(self, inout out: String)` appends a value's text; `x.to_string() ->
  String` and `print(x)` go through it. Everything that printed before prints exactly as
  before (integers, bool, str, String, enums without payloads: same C, same text); the rest is
  derived: `P { x: 1, y: -2 }`, `Circle(3)`, `Dot`, `Some(Pair { a: 1, b: "x" })`, `(1, "one",
  true)`, `(5,)`, `[1, 2]`, `{"k": 1}` (slot order), `Box(...)`, `Ok(())`. Text inside another
  value is quoted, with `\"`, `\\`, `\n`, `\t`, `\r` escaped; on its own it is printed raw. Type
  and variant names are spelled as `print` spells variants (resolve.shown). An own Show is
  used wherever the value appears (`[#2!9, #1!5]` for a List of Jobs).
- **Iter**: `for x in e` over a type with its own Iter runs on a copy of e, owned by the loop
  (`it := e; loop { r := it.next(); if r is None break; x := r's item; body }`), so the
  original is unchanged; break, continue, return and `?` drop what they leave. Ranges, Lists
  and arrays keep their own loops (same IR, same C; since C303 a List's loop also runs over
  its own share of the List, "C8.20"). `I: Iter` is met by List, arrays and own impls.
- **Drop**: a record's own `drop` runs exactly once per value, when its last holder goes. A
  record with its own Drop is laid out as a pointer to a shared buffer holding its fields
  (`struct t_R { struct td_R *p; }`, made by `rnew_R`): every copy shares it (a count, as for
  Box), and the last drop runs `drop` and then drops the fields in declaration order (a holder
  that `drop` hands the value to keeps it alive; values in one scope go in reverse order of
  creation, as before). A write to a shared value first makes a copy of its own, through the
  type's own Copy if it has one (a resource type can make a new resource there), else field by
  field as any copy makes them; from then on there are two values, each dropped once. Across
  threads, every buffer a value reaches is made unique when it crosses (C8.1), but a value
  captured by a spawned closure, sent while still held, or handed out by `Mutex.get` is still one
  value, dropped once, since 0.10.7 ("C8.126"; before, it crossed as a value of its own). Drop is for records only, for all of their instances
  (`impl[T] Drop for R[T]`, no bounds), and `drop` can't declare capabilities, because it
  runs wherever the last holder goes (a closure's environment, another thread, a container's
  glue), where no `uses` could be checked (E0606); calling `.drop()` is E0115; such records
  can't cross the C boundary (E0803).

**Own impls and the orphan rule.** `impl Eq for Name { ... }` (or any of the seven) is allowed
only in the package that defines the type; a file in no package counts as the program's own
(so the tests' single files and their lib/ modules can). Anything else is **E0604**: a built-in
type ("defined by the language core"), a prelude type (Option, Result, Ordering), a type of
another package ("defined by package `geo`"), or a type parameter (`impl[T] Eq for T`). The
impl is then left out. A generic impl may have bounds (`impl[T: Show] Show for Tagged[T]`); it
applies to the instances that meet them. Lowering finds an own impl through ir.Ir.impls: after
every pending body, `scan_impls` instantiates the impl's method for every concrete record and
enum type the program made that has one (and the bodies that brings in), and the glue
(`eq_`, `cmp_`, `hash_`, `show_`, `copy_`, `drop_`, `uniq_`) calls it.

**Bounds in generic code.** A generic body may use an operation on a type parameter only when
its bounds promise it: `==` needs `T: Eq`, `<` and `compare` `T: Ord`, `print`/`show` `T:
Show`, `.copy()` `T: Copy`, `for` `T: Iter`, `List[T].contains` `T: Eq`, and `Map[K, V]`, also
in a signature, `K: Hash + Eq`; a call to a function with bounds passes them on. Otherwise
**E0605** "`==` needs `T: Eq`", with a fix that adds the bound (`: Eq` after the parameter, or ` +
Eq` after its last bound; the compile-fail runner holds every fix to compile). Instances are
checked with concrete types, which can't tell a T from the type it stands for, so the check is
a pass of its own (`abstract_bodies`): after every body, each generic declaration that has an
instance (prelude ones aside) is checked once more with its type parameters as `T_PARAM`
types, which have exactly what their bounds say (Ord and Hash promise Eq). The pass works on
a copy of the checker (a copy-on-write share of its state), keeps only its E0605s (everything
else it could find, the instances found, or will find, with real types) and is skipped
entirely in a program without generic instances (compiler/ itself). So E0605s come after
every other diagnostic of the program, each bound once per body, and a generic declaration
that is never used is still not checked.

**Codes.** New: E0604 (orphan rule), E0605 (missing bound, with a fix), E0606 (a Drop impl
that doesn't qualify). Changed messages (E0401, E0601, E0701): an operation on a type that
lacks the trait says which trait and which part, e.g. "`==` needs `Eq`, which List[Chan[i32]]
doesn't implement (its part Chan[i32] doesn't)", with a help for handles and fn values;
"Map[...] can't be a Map key: it doesn't implement `Hash`"; `for` over a type without Iter keeps
its message and its help now mentions Iter.

**Zero cost.** Derived operations are the glue there was (eq_, drop_, clone_, the Map glue,
print's own code), plus glue for what had none (cmp_, hash_ for new key types, show_, copy_).
The C of every program that compiled before is byte for byte the C it had: all 65 run tests,
examples and benchmarks, and eiderc's own (123,423 lines), compared against the seed with the
old prelude. Map equality, ordering, printing and copying of other types is new code; own
impls are calls. Benchmarks (`REPS=11 sh scripts/bench.sh target/eiderc-before:target/before
target/eiderc-next`, before = eiderc at 722b20e, 16 cores, gcc -O2, median wall time):
list_copies 3 ms / 3 ms, state 4 ms / 4 ms, str_append 4 ms / 4 ms, eiderc `emit-c
compiler/main.ei` (19,456 lines) 179 ms / 179 ms. The bounds pass costs nothing there (eiderc
has no generic instances); in a program with them it rechecks each used generic body once.

**Known limits.** A program that shadows a language trait can't implement that trait. The order of a Map's printed
entries follows its slots (fixed for a given insertion history, not sorted). `main`'s `Err` is still printed only for the types C8.2 lists.

**Oracle changes** (`BLESS=1`, reviewed): only messages, positions unchanged. Tests whose
program became valid were changed to keep failing with the same code at the same place,
with a type that still lacks the trait (a Mutex, Chan, Task or fn value inside): e0401_*
for `==` on Maps, Lists of Maps and records holding Maps, `<` on Lists, tuples and bools,
printing records, payload enums, Lists and Options; e0701_* for List and record keys;
tests/checks' e0401_map_equality and e0701_list_as_key. e0603_bound_on_fn names traits that
don't exist (`Display`, `Order`), since `Show` and `Eq` now do; the pass test
s2_heap_generic_map_unify adds the `K: Hash + Eq` its `Map[K, V]` parameter now needs. The
IDE goldens count 28 more prelude symbols. The compile-fail coverage lines count 51 codes.

**Tests.** Run (compiler/tests/run, recorded output checked by hand): `traits_derived`
(printing, `==`, Map equality, ordering, sorting, `compare`, Map keys of records, enums,
tuples and Lists, hashing, `to_string`/`show`, `.copy()` with a Mutex inside), `traits_custom`
(own Eq + Hash as Map keys, own Ord sorting, own Show inside derived text, own Copy, a
generic impl with a bound), `traits_iter` (user iterators, owned items, break, continue,
return and `?` in the loop, nested loops, a generic iterator), `traits_drop` (once under
sharing, reverse order, `drop` before fields, copy on write with and without an own Copy, in
Lists, Maps, Boxes and Options, `?`/return/break/continue, threads: created there, sent
through a channel, replaced in a shared Mutex, captured), `traits_generic` (bounds met by
derived and own impls); every run is also leak-checked and run under the sanitizers.
Compile-fail: `e0604_*`, `e0605_*` (each fix compiles), `e0606_*`, `e0601_copy_*`,
`e0601_ord_without_eq`, `e0701_custom_eq_no_hash`, `e0115_drop_call`,
`e0602_iter_next_not_option`, `e0401_contains_no_eq`, `e0401_for_record_no_iter` in
compiler/tests/check/fail and one per new code in tests/checks; pass: `c84_traits_ok`,
`c84_shadow_ok`; several errors: compiler/tests/check/multi/traits.ei; packages:
compiler/tests/pkgs/app/orphan.ei (an impl for another package's type).

## C8.5: capabilities per package

Wave 2, item 8.5 ("Language work" item 5): `ffi` stops being a property of call chains and
becomes one of packages, so std callers write `uses fs`, never `uses ffi`, and the package
manager learns what a package can do from the compiler instead of scanning its text. Code:
check.ei (`needs_cap`, used by the capability checks of `call_decl` and `fn_as_value`),
resolve.ei ("capabilities per package": `package_caps`, `grant_diags`, `caps_json`), lock.ei
(`Manifest.grants`), main.ei (`eiderc caps`), core/sys.ei; eider-pkg's `caps.ei`.

**`ffi` stays inside its package.** A package is a module's package as resolve.ei knows it
(`Module.pkg`, "C8.3"); the files in no package and the prelude count as one package.

- Calling an `extern` function needs `ffi` in the caller's `uses` (E0201) and an `unsafe`
  block or `unsafe fn` (E0802), as before ("C7: FFI"): the function that crosses into C says
  so. Inside a package `ffi` propagates like any capability: a wrapper with `uses ffi` asks
  its callers in the same package for it (compiler/tests/check/fail/e0201_ffi_via_wrapper.ei
  is unchanged).
- Across a package boundary it doesn't: calling a function of another package (or using it
  as a value) needs the callee's capabilities **except** `ffi`. `unsafe` stays local: an
  `unsafe fn` of another package still needs `unsafe` at the call (E0802).
- The real capabilities (`io`, `fs`, `net`, `clock`, `threads`, ...) propagate across
  packages as before. So every function that reaches the OS declares what it does, down to
  core: core/sys.ei's wrappers declare their real capability next to `ffi` (`read_file`,
  `write_file`, `list_dir`, `kind`, `mkdir`, `remove`, `rename`, `symlink`, `cwd`,
  `realpath`: `fs`; `write_fd`, `read_fd`, `args`, `getenv`, `exit_now`: `io`; `run`: `io, fs,
  net`), and the buffer and text helpers (`lit`, `to_string`, `send`, `send_all`, `take`,
  `take_all`, `error_text`) only `ffi`, so they cost their callers nothing (without the real
  ones, `sys.read_file()` would have become callable with no capability at all). std was
  reviewed function by function and already declared the real ones: `fs` for files, `io` for
  the standard streams, the environment, the arguments and exiting, `io, fs, net` for running
  a program (a child can do anything); `bytes`, `fs.join`, `fs.normalize`, `fs.sort`,
  `proc.captured` and the like declare nothing.
- A `uses ffi` on a function of a package with no unmanaged code is accepted and means
  nothing outside its package (code written for the earlier rule; the migration below
  removes it). `comptime` may now call core's text helpers (`sys.lit`), which ask for nothing;
  the wrappers that reach the OS still need a capability, which comptime never has.

**A package's capability use** (`resolve.package_caps`), computed from the loaded program
after resolution (no checking needed, so it works on programs with errors): over the modules
of the package that the program loads, every capability named in the `uses` clause of a
function (free functions, methods, trait methods; not `test` blocks, which are checked with
every capability) other than `ffi`, plus `ffi` when the package has unmanaged code: an
`extern` function, an `unsafe fn` or an `unsafe` block. A word that isn't a capability is
E0203 where it is written and adds nothing. Each capability is kept with its first use
(function, file, line, column), in module load order, then item order (a method before its
impl); for an extern, `ffi` comes before the extern's own `uses`.

**Grants** (`resolve.grant_diags`, at the end of loading, after the import errors, so they
come before any checking error). The entry file's package is granted everything; `core` and
`std` are the toolchain's and need no grant (core is the one package the toolchain grants
`ffi`; std has no unmanaged code, and its real capabilities reach every caller through its
functions' `uses`). For every other package P that a module of package D imports (by name or
by path; D's first import of P in load order; D a package other than P), each capability P
uses must be in D's grant to P, the `uses = [...]` of `[deps.P]` in D's eider.toml (absent:
none). Otherwise **E0204**, at that import in D's file, once per (D, P, capability):

```
error[E0204]: package `fsdep` uses capability `fs` in `save` (fsdep.ei:5) but is only granted []
  --> app/main.ei:2:1
  help: to allow it, run `eider grant fsdep fs` in <dir> (it adds "fs" to `uses` in [deps.fsdep] of its eider.toml)
```

For `ffi` the message names the extern, the `unsafe fn` or the function holding the `unsafe`
block, and the help adds "; it declares `extern` functions: unmanaged code" or "; it has
`unsafe` code: unmanaged code" inside its parentheses. The help is text, not a machine-applicable fix: the edit is
in another file. Grants are per edge, so a dependency's dependency is held to the grant its
own eider.toml gives (in the store or .vendor copy). Imports from files in no package are not
held to grants (such a file is a program of its own; it can import packages only by path).

*Per reachable module (#60, 0.10.2).* "Each capability P uses" means: uses in the modules of P
that D's code can reach (`resolve.reached`), not everything the program loads of P. Those are
the modules of P that D's modules import, the modules of P these import, and any module of P
that holds an `impl` for a type or trait declared in a module already reached (a holder of the
value can call such a method without importing the module it is written in). So a package that
imports only the pure part of another grants it nothing, even when the program also loads the
rest: an OpenAPI package that imports `http`'s types need not grant `net` because the
application loads `http.server` (compiler/tests/pkgs/app/grants_module.ei, grants_impl.ei). A
function's `uses` clause is the over-approximation this rests on: code in a reached module
that can do `net` says so in its signature.

**`eiderc caps <file>`** loads the program as `check` does (an import that can't be loaded,
such as a dependency of a package checked on its own without a lock, is left out and not
reported: the command answers for what it can see) and prints one JSON line per (package,
capability) in the order above:
`{"package":"fsdep","dir":"<dir>","cap":"fs","kind":"uses","fn":"save","file":"fsdep.ei","line":5,"col":5}`,
where `kind` is `uses`, `extern` or `unsafe`, `fn` is `name` or `Type.name`, `file` is
relative to the package's directory, and a file in no package has `"package":""` and
`"dir":""` (and its path as `file`). It exits 0, or 2 when the file can't be read.

**eider-pkg** (`packages/pkg/caps.ei`) no longer scans text. After resolving, for every
locked package it runs `$EIDERC caps` (`EIDERC` defaults to `$EIDER_ROOT/target/eiderc`) on a
probe package in `$EIDER_HOME/tmp/caps-<name>` (#10): an eider.toml that depends on the
package, an eider.lock that locates every package of the graph (`path+<its directory>`), and
a program that imports, by name, every module of the package (`import http`,
`import http.server`, the quoted `import "http/my-mod"` where a segment is not an identifier;
until #10 the probe was one file importing each module by its absolute path; a package over
4 MB of source is split over several probes, and the answers are kept: "C8.125"). So the probe
resolves the package as any program does, through eider.lock. The modules are its
entry module and every other `.ei` file a depender could import (`caps.modules`: not the
`main` program, not `tests/`, `test/`, `examples/`, `bench/`, `benches/`, `scripts/`, `docs/`,
`target/`, `deps/`, hidden directories or a nested package; a package that is only a program
counts its `main`). So the set covers `import http.server` as well as `import http` (#141),
while a test program, a comment or a stray word doesn't count. A file no import by name can
load (a `.` in its path besides `.ei`) is not imported by the probe; it counts when a module
of the package loads it by path, since `caps` reports every file of the package it loaded. That is for the root's direct
dependencies; a dependency's dependency is probed with its entry module alone (its `main`
when it has none), what its depender's program loads being that library's business, and
held to the intersection of its dependers' grants. `scripts/eider-pkg` sets
`EIDERC` to the seed's compiler (`target/eiderc`), which has `caps`.

**Grants written by the tooling** (#135, `packages/pkg/grants.ei`, main.ei `sync_from`). The
grant stays the recorded consent the compiler holds a package to, but eider-pkg writes it:
`add` grants the package what it uses (`--confirm` asks, `--no-grant` writes none and stops
before the lock, `--uses` is an explicit list that must cover the use); `fetch` and `update`
compute every direct dependency's set again and narrow a grant that holds more (a note), and
stop with a per-package diff, before writing eider.toml or eider.lock, when the set holds
more than the grant, until `--grant <pkg>,...` or `--grant-all` accepts it. `grant` and
`revoke` edit one `uses` line by hand. A `[policy]` (`deny = [caps]`, `[policy.allow] <cap> =
[packages]`) bounds every grant the manifest makes, automatic or explicit. Edits rewrite only
the `uses` of one `[deps.<name>]` table (a multi-line array becomes one line, its trailing
comment kept) or add one after the table's last key. Transitive packages are held, as before,
to the intersection of their dependers' grants, and the error names every missing capability
and the `uses = [...]` that covers them. E0204's help names the command:
`to allow it, run \`eider grant fsdep fs\` in <dir> (it adds "fs" to \`uses\` in [deps.fsdep]
of its eider.toml)`.

**Migration, staged.** The seed still asks for `ffi` along call chains, and it builds
compiler/, std/, core/ and everything verify.sh builds with it (packages/, eider-pkg,
tests/run, tests/std, tests/checks). So:

1. Now (this item): the compiler has the rule, `eiderc caps` and E0204; core/sys.ei's
   wrappers declare their real capabilities (every caller already did, so the seed builds
   everything as before); the package fixtures grant what they use; eider-pkg asks the
   compiler. compiler/, std/, packages/, tests/ and examples/ keep their `uses ffi`, which the
   new compiler accepts. What only the new compiler builds is written without it: the new
   tests (compiler/tests/{check,run,pkgs}, tests/pkg/run.sh's programs) and eider-analyzer
   (built by compiler/ as the seed builds it), whose grants are now what the compiler reports
   (eiderc `io, fs, net, clock`, json nothing).
2. After the next seed: run `sh scripts/migrate-caps.sh compiler std packages tests` (it
   removes `ffi` from every `uses` clause of files without `extern` or `unsafe` and without a
   path import of such a file; core/sys.ei and the FFI tests keep theirs), fix the comments
   that quote a signature (ide.ei's `analyze`), BLESS the diagnostics whose fix columns move,
   change eider-pkg's `init` template to `uses io`, drop the `EIDERC` default from
   scripts/eider-pkg, the "`uses ffi` everywhere" rule from "Writing the compiler in today's
   Eider" and the known limit from LAYERS.md. test-compiler.sh ("migration") already runs the
   script on a copy of core, std, packages and compiler and holds the result to checking
   (compiler/main.ei, eider-pkg, the fuzzer) and to the package tests. The three tests/checks
   cases below need that seed to pass verify.sh's compile-fail leg: the seed doesn't check
   grants and asks for `ffi` where they have none.

**Tests.** compiler/tests/check/fail: `e0204_method_fs` (a grant of `io` to a package whose
method uses `fs`), `e0204_unsafe_fn` (an `unsafe fn` without an `ffi` grant),
`e0201_std_needs_fs_not_ffi`, `e0201_core_wrapper_needs_fs` and `e0201_core_os_needs_net`
(core/os.ei's `sock_open` from another package needs `net`; the fix adds the real
capability and then compiles); compiler/tests/check/pass/c85_std_without_ffi.ei (std's
bytes, env, fs, io and proc with the real capabilities only); tests/checks/fail:
`e0204_ungranted_fs`, `e0204_ungranted_ffi` (an extern granted only `io`) and
`e0802_unsafe_fn_other_package`; compiler/tests/run/caps_std.ei (files, streams and
arguments with `uses io, fs`); compiler/tests/pkgs: `grants_ok` (an extern package and an
`unsafe`-block package granted `ffi`, called without `uses ffi`), `grants_fs` (one E0204 per
capability, a method named `Log.show`), `grants_chain` (E0204 in a dependency, against its own
eider.toml) and `caps` (`eiderc caps` of a program); compiler/tests/unit/lock.ei (grants read
from eider.toml); tests/pkg/run.sh ("capability grants": an ungranted `fs` dependency is
refused by `add`, an extern package needs `ffi`, a module the entry imports counts and a test
program doesn't, `uses ffi` without unmanaged code and core need no grant, the granted
packages run without `uses ffi`, and a grant removed from eider.toml after the fetch is E0204
when building).

## Reachable functions: `eiderc reach`

`eiderc reach <file.ei>` prints every function the program can reach from `main`, one name
per line (#119; decision C934). `eider-pkg audit` uses it to tell whether a function an
advisory names is in the built program. Code: compiler/reach.ei, and two lines of main.ei.

The typed IR holds every function of every loaded module, called or not, so the dump of
`eiderc ir` cannot answer this. `reach.list` walks the IR from the roots: `main`, each
`export fn`, and each function that implements an operation trait for a type (`Ir.impls`:
the glue for `==`, ordering, hashing, `Show`, `copy`, iteration and drop calls these
without an S_CALL). The edges are S_CALL, S_CLOSURE and S_FNREF (the function in `a`) and
S_DYN (the function in `a`, and one per method of the trait, as integer operands). The
result is an over-approximation: a function that is not printed is not called by the
program, and one that is printed may still never run. Tests are not roots.

Names are printed as programs write them, not as the IR mangles them (`reach.shown`):
`server__0http__listen` is `http.server.listen`, `deep__0lib_ssub_sdeep__inner` is
`lib.sub.deep.inner`, and the module of a package's own `<package>.ei` is the package name
alone (`lib.used`). An instance of a generic function keeps its type arguments
(`lib.first[i32]`), a method is `lib.Point.get`, a closure `<function>.closure<n>`.
Functions outside packages keep their IR names.

Like `ir`, the command checks the program first and prints nothing but the errors when it
does not compile. Tests: tests/pkg/audit.sh ("eiderc reach lists the reached functions",
and the audit steps, which depend on it).

**eider-pkg** (`packages/pkg/audit.ei`, `osv.ei`, `vet.ei`). `audit` loads `eider.lock`
and every `.json` under the advisory directory (osv.ei: a small JSON reader, since
eider-pkg depends on eider-toml only, and the OSV fields it needs), matches name and
version (`osv.affects`: the `versions` list, or the events of a SEMVER range in version
order), and runs `eiderc reach` once, only when a match names functions. `vet` reads
`supply-chain/audits.toml` with eider-toml's flat reader (`audits.<package>.<n>.<key>`,
`imports.<name>.path`), and `vet.check` gives the verdict for one package from its
version, hash and grant. Both commands return their exit code (`main.finish`: 0, 1, or 2
for an Err), unlike the other commands, which exit 1 on any error.

## C8.6: references by default

Wave 3, item 8.6 (docs/design/memory-model.md, "Bindings", "The protection rule", "Build
order" 2): `let` of a place refers to it, `let mut` is a mutable alias, fresh values are
owned, pattern bindings do the same, invalidating writes while a reference is alive are
errors with a fix, and `var` was deprecated with a mechanical rewrite (`eiderc migrate-var`)
and removed in 0.7.5 ("Removal of `var`" below). Code: check.ei's "References" section (and
`let_ref`, `let_pat`, `compile_match`, `arm_body`, `call_decl`'s exclusivity), parse.ei
(`at_mut`, `at_removed_var`), ir.ei (S_NOTE, S_CHECK), lower.ei (S_CHECK). `compiler/`
used none of the new syntax until the seed that has it.

**Bindings.**

- `let x = e` where e is a place rooted at a variable in scope (a variable, a field, an
  element, any chain of them: `orders[i].items[j]`) binds a read-only reference: x has no
  storage of its own; it names that place, whose indices are evaluated once, when x is bound
  (and bounds-checked then: S_CHECK). Every use of x reads the place as it is at that use;
  since 0.7.7 no write to the place may happen while x is still used later (E0308, "Scalars
  are copied" below), and a place of a scalar type is copied instead of named. Anything else
  (a call, a literal, a constructor, an operation, `if`/`match`/block, a field of a call's
  result) is fresh and owned, as before.
- `let mut x = place` is a mutable alias (Reading A) of a non-scalar place: writes through x
  write the place, and writes to the place are seen through x. (A scalar place is copied.) The place's variable must be writable (a
  `let mut`, an `inout` parameter, a mutable alias); otherwise **E0307** "`let mut x` would
  be a mutable alias of `p`, which is read-only", with the fix `.copy()` after the
  initializer (when the type has Copy), and checking goes on as if the fix were there.
  `let mut x = fresh` is an ordinary mutable local.
- Pattern bindings: a `match`/`if let`/`let (..)` whose scrutinee is such a place binds
  references into it (into the payload of an enum: `Pending(o)`); `mut x` (a new pattern
  form: the contextual word `mut` before a binding) is a mutable alias into it, with E0307
  when the scrutinee's variable is read-only (fix: `.copy()` after the scrutinee). A fresh
  scrutinee's bindings own their parts, as before; `mut` makes them mutable.
- `mut` is a contextual word, not a keyword: it means `let mut` or `mut x` only when a name
  follows it, so `let mut = 1` still declares a variable named `mut`.
- Escapes are values: storing, returning, capturing (closures, `spawn`) or passing a
  reference into an owned position clones what it refers to, through the ordinary `take`
  (a copy-on-write share), silently. Passing a reference as an ordinary argument is a borrow
  as for any place.
- `for x in xs` keeps its own copy of each element (unchanged: the charter names `let` and
  pattern bindings only, and the body may still write or push to the List). Since C303 the
  loop runs over a snapshot of the List taken when it starts (as over an array or a Map,
  "C8.20"); before, it read the List place again at each iteration, so it saw the body's
  writes and pushes.
- `var` (deprecated; removed in 0.7.5) kept making its own copy, so every existing `var` meant what it did.
- Exclusivity (E0301) counts a reference as the variable its place is rooted at (the whole
  variable, whatever field it names; "Exclusivity by field path" below): `f(inout
  xs, o)` with `o = xs[0]` is E0301 "`o` refers into `xs`, which is borrowed mutably by
  another argument of this call" (fix: `.copy()` at o's binding), and `f(inout ys, inout
  xs)` with `ys` an alias of `xs` is E0301 too.
- Assigning to a `let` reference is E0303 as for any `let` (message, help and fix unchanged
  while `var` existed; the fix `let mut` is the one the checker offers now).

**The protection rule** (E0308). While a reference is alive, until its last use on any
path, no write may free, move or reinterpret memory it points into. The checker notes in
the IR (S_NOTE, a checker-only statement) every reference's binding and use, and every
write that may invalidate one: an assignment (S_STORE), an `inout` argument (of a call, of
a method's `inout self`, of `show`), a resizing builtin (`push`, `pop`, `clear`, `insert`,
`remove`, `push_str`, `append`, `push_byte`); writes are noted only while a reference is in
scope, and never for temporaries. After every body, `protect` runs a backward liveness pass
over each function that has references (structured: both branches of an `if`, loops to a
fixed point, `break`/`continue`/`return`/`panic` cut the paths) and checks each noted write
against the references live after it. A write to place P invalidates a live reference to R
when P is a prefix of R, comparing any two indices as equal (the charter: `orders[i]` and a
resize of `orders` conflict whatever `i` is), and the rest of R's path goes through heap
memory (a List element, the fields of a record with its own Drop) or an enum payload.

**A reference is in use until the access through it is made** (0.10.6, "C8.121"). A use is
noted where the reference's name stands and again at every IR statement that reaches memory
through it: the read, store, drop, move, tag test or bounds check of a place reached through
the reference, a call or builtin that takes such a place as an `inout` argument or as its
receiver, a closure that captures it by reference, and the binding of another reference
through it. That statement comes after the other operands of the expression (the index, the
value assigned, a later argument), so those operands run with the reference live: a write
in one of them that would be an E0308 before a later use of the reference is an E0308 here.

So:

- allowed: writes to places the reference does not overlap (another variable, another field
  of the same record), any write after the last use, a write on a path that never reaches a
  use (`if ... { xs.clear(); return }`), a loop body binding a new reference each iteration,
  and plain writes to scalar fields and elements whose `let` is a copy (0.7.7: the
  references this section used to allow to see such writes, a write that replaced the
  referenced value itself and the resize of a container a reference names, are E0308 now,
  see "Scalars are copied");
- errors: `xs.push` while a reference into `xs[..]` is alive; `xs = ...` or `inv = ...`
  while one points into their elements; `j = Done` while a binding refers into j's payload;
  `f(inout xs)` while one points into xs's elements.
  The same inside one expression whose access through the reference comes last:
  `o[f(inout xs)]`, `a.push(f(inout xs))`, `a = f(inout xs)`, `g(inout a, f(inout xs))`
  with `o` or `a` into xs's elements, also as the reference's last use.

E0308 "can't call `push` on `orders` while `o` refers into it" / "can't assign to `j`
while `name` refers into it" / "can't pass `xs` as `inout` while `a` refers into it", at the
write; help: "`o` is used after this change, which may free, move or replace what it refers
to; use it before the change, or bind a copy with `.copy()`"; fix: `.copy()` after the
reference's initializer (or its pattern's scrutinee), which makes the binding own a value.
No fix when the type lacks Copy (a Chan inside) or in a generic body (`.copy()` would also
need a `Copy` bound; the help says so). The E0308s come after every other diagnostic of the
program (they need every body), in source order per function, once per write.

**Lowering.** A reference is its place: lowering emits the place's C lvalue
(`orders.d[t3].qty`) at each use, with the index temporaries computed at the binding, and
copy-on-write uniqueness on the path before each write through an alias, exactly as for a
write to the place itself. No clone, no drop, no storage. A `let` of a place, a pattern
binding of a place and a `match` on a place no longer copy anything, so programs that used
`let` and `match` on places get smaller C with fewer clones and drops (below). Notes are
removed from the IR before checking ends; S_CHECK lowers to the place's bounds checks only.

**Choices the charter left open** (the simplest sound one each time):

1. A reference is the place re-derived at each use, not a C pointer variable. A pointer into
   a List's buffer would go stale when a plain write elsewhere on the path makes a shared
   buffer unique (copy-on-write moves it; the charter allows plain writes while references
   live), and refreshing pointers after every such write needs liveness in lowering. The
   re-derived place has the same cost as a pointer for paths through locals, fields and
   arrays (the C compiler computes the same address), and costs a bounds check per use
   through a List (one that never fails: the protection rule forbids the resize). C pointer
   variables for heap paths are the remaining step (below).
2. "Place" is syntactic: a variable, field or element chain rooted at a variable in scope.
   A field or element of a fresh value (`f().x`, `make()[0]`) is fresh.
3. The liveness is flow-sensitive but path-insensitive per structured block: a use on any
   path after the write counts; loops iterate to a fixed point.
4. A reference *to* a container (not into it) is not invalidated by resizing it, and a
   write that replaces exactly the referenced place is plain: the reference sees the new
   value. Only a heap or payload step between the write's place and the reference counts.
5. Records with their own Drop live in a shared buffer (C8.4), so their fields count as
   heap memory for the rule.
6. Fixes: always `.copy()` at the binding (the charter's "take a `.copy()` first"); never a
   fix in generic bodies or for types without Copy. For a mutable alias the help adds that
   writes then change only the copy.
7. E0303 keeps its message, help and fix (`var`) byte for byte (first-diagnostic rule; the
   fix keeps the old meaning).
8. `mut` is contextual, and per binding in patterns (`let (mut a, b)`), with no `let mut
   (a, b)` form (one way to do one thing).
9. `for` loop variables stay copies; Map values are never places (`get` returns a value),
   so nothing refers into a Map; Box contents are reached only through methods, so nothing
   refers into a Box either.
10. `var` is deprecated without a diagnostic: a warning would change the output of every
    program that uses it (and the first-diagnostic contract). The deprecation is the
    documented rewrite, `eiderc migrate-var` and scripts/migrate-var.sh.
11. Migration: `var x = place` becomes `let mut x = place.copy()` and `var x = fresh`
    `let mut x = fresh` (the charter), `var (a, b) = e` becomes `let (mut a, mut b) = e`
    (`.copy()` when e is a place). Not rewritten (left as `var`, which still works): a place
    whose `.copy()` differs from the implicit copy `var` made (a Mutex inside: `.copy()`
    makes a new one; a record with its own Drop: `.copy()` gives it a buffer of its own; an
    own Copy: `.copy()` runs it), a `var` of a place in a generic body (`.copy()` could need a bound; a fresh value there is rewritten),
    and code no concrete body checks.

**Migration of `var`** (historical: `eiderc migrate-var` and scripts/migrate-var.sh were removed
with `var`, "Removal of `var`" below; eiderc 0.7.4 and earlier still have them). `eiderc migrate-var <file>` prints the file with its rewrites; the
file is checked as the entry (a module without `main` is fine), else as the module a
one-line entry in its directory imports (a module whose names clash with the entry's
builtins, like compiler/lower.ei's `fn print`). scripts/migrate-var.sh runs it over files
and directories (EIDER_ROOT, EIDERC as for the other migrations). compiler/ keeps `var`
until the seed has 8.6 (the seed must build compiler/); test-compiler.sh ("migration")
runs the script on a copy of core, std, packages and compiler: no `var` is left in them,
compiler/main.ei, eider-pkg and the fuzzer check, the package tests pass, and the migrated
compiler, built by this one, emits byte-identical C for compiler/ (its meaning is
unchanged). compiler/tests/migrate/var.ei has the hand-checked expected rewrite (var.out).

**Existing code under the new meaning.** A `let` of a place whose place is written while the
binding is still used later saw the write; under the old meaning it kept its copy. `eiderc
audit-refs` (0.6 to 0.7.6) listed every such site; the repository's were fixed with `.copy()`
(compiler/, std, packages, tests: 114 bindings in compiler/ alone). Since 0.7.7 the checker
refuses every such site itself (E0308, "Scalars are copied" below), so `audit-refs` and its tests
were removed. The sort in compiler/tests/run/traits_{custom,derived,generic}.ei got the `+ Copy`
bound E0605 asks for, and std/task.ei moves a token's children out with `take` (a List of Tokens
has no Copy).

**Codes.** New: E0307 (a mutable alias of a read-only place), E0308 (the protection rule).
Changed: none of the existing messages; E0301 gains the two reference cases above.

**Oracle changes** (`BLESS=1`, reviewed): only additions: the new compile-fail cases and the
pass case in the runner outputs (tests/checks, compiler/tests/check), the coverage lines
(52 to 54 codes), the new cases' check.json and the multi case refs.check.{json,err}. No
recorded output of an existing program changed. The IR goldens (compiler/tests/ir: forms,
generics, heap, threads) lost the copies and drops of `let` and `match` on places (for
example `label` in heap.ir: one clone instead of two and a drop).

**Tests.** Run (hand-checked expected output, leak-free, sanitizers): compiler/tests/run/
refs.ei (references seeing writes, an index evaluated once, `let mut` aliases both ways,
fresh `let mut`, `.copy()` independence, escapes by return, push, closure capture, a
reference to the list itself, nested places through `inout`, `mut` payload aliases in
`match`, `if let`, tuple patterns of a place and of a fresh tuple, references bound again in
a loop that grows the list, `var` still copying); compiler/tests/run/traps.ei now also traps
an out-of-bounds reference that is never read (S_CHECK). Compile-fail (compiler/tests/check/
fail; the cases with a number in them use a String since 0.7.7, "Scalars are copied"): `e0307_*` (parameter, `let` binding, reference, pattern binding, `let` pattern,
closure capture, `for` variable; every fix compiles), `e0308_*` (push, clear, pop,
assigning the list and the enclosing record, an enum payload in `match` and `if let`, an
`inout` argument and `inout self`, the next loop iteration, a mutable alias, a record with
its own Drop, through an alias of the list, no fix for a Chan and in a generic body),
`e0301_alias_read`, `e0301_alias_two_inout`, `e0303_assign_ref`; tests/checks:
`e0307_mut_alias_of_param`, `e0308_push_while_referenced`; pass: `c86_refs_ok` (what the
rule allows); several errors: compiler/tests/check/multi/refs.ei; parse:
compiler/tests/parse_ok/refs.ei (`let mut`, `mut` patterns, a variable named `mut`);
migration: test-compiler.sh's migration leg. (compiler/tests/migrate/var.ei was removed with `eiderc migrate-var`.)

**Benchmarks** (`REPS=15 sh scripts/bench.sh target/eiderc-before:target/before target/eiderc-after`, before =
eiderc at b1aae4c, after = eiderc built by itself with C8.6, 16 cores, gcc -O2, median
wall time): list_copies 3 ms / 3 ms, state 4 ms / 4 ms, str_append 4 ms / 4 ms, eiderc
`emit-c compiler/main.ei` (20,570 lines) 178 ms / 181 ms. The compiler is 1.7% slower on
itself: compiler/ binds references almost everywhere, so the notes and the liveness pass run
for nearly every function (programs without references skip the pass).

The generated C is the same or smaller for every benchmark, tests/run program, example and
the compiler (19 programs, 7 byte-identical: those with no `let` or `match` of an owned
place): 137,817 to 137,518 lines in all, clone and drop call sites 7,750 to 7,486
(compiler/main.ei: 131,152 to 131,073 lines, 7,253 to 7,024; tests/run/heap.ei 147 to 134;
tests/bench/state.ei 76 to 74).

**Remaining.** C pointer variables for references through heap memory: done for read-only
references in C8.54 (choice 1 no longer holds for them). `var` is removed ("Removal of `var`").

**Removal of `var`** (0.7.5, issue #2, decision C897). `var` becomes a compile error at once,
with no warning stage (fix forward: a new language keeps no second spelling and no
compatibility period; the deprecation C33 said was silent had lasted since 0.6). A statement
that starts with `var` and a name, or with `var (...) =`, is the syntax error **E0001**
"`var` was removed: write `let mut`" at the keyword; its help shows the replacements
(`let mut x = e`, `let mut x = e.copy()` for a copy of a place, `let (mut a, mut b) = e`); there
is no machine-applicable fix, because `let mut x = place` is an alias of the place, not the copy
`var` made, and only the author knows which was meant. The word is not reserved any more:
`var` is an ordinary identifier (`intern.S_VAR`, interned after `Self` so that the parser can
recognise the removed statement; `K_VAR` is gone and the keyword ids after `let` moved down
by one, `LAST_KEYWORD` is 29), so the generated lexicon of the tools (scripts/gen-lexicon.sh)
has 30 keywords and eider-analyzer and tree-sitter-eider no longer know `var`. No new error
code: it is E0001, like the bare `@name(...)` removed by C813; `eiderc migrate-var`,
scripts/migrate-var.sh, `check.var_fixes` and the migration leg's `var` step are removed (the
rewrite needs the old parser; use eiderc 0.7.4 or earlier on old code).

The repository was migrated first with the seed's `eiderc migrate-var` (scripts/migrate-var.sh
over compiler/, std/, core/, packages/, tests/, examples/), which rewrote every `var` it could;
the rest were compile-fail cases, parse tests and code in a generic body or of a type without
a usable `.copy()`, done by hand: statement-start `var x = fresh` became `let mut`, `var x =
place` `let mut x = place.copy()` (Copy types), and the cases that relied on a `var` sharing a
value became an element of a List (which owns its copy): traits_drop's two "written while
shared" cases, tests/run/dyn_trait.ei (a `dyn` has no `.copy()`), and threads_chan's pipeline
(a Chan has no Copy, so the channels live in a List). std had one `var` left, not six (C100 counted
std/task's, which the later work had already removed): std/sort's `var a = xs` is a List built
by `for x in xs { a.push(x) }`, an independent copy that needs neither `T: Copy` (which
`xs.copy()` would add to the public API) nor a mutable alias of a read-only parameter (E0307).
No language feature was needed; a way to copy a Copy-free share stays unneeded as long as an
element pushed into a List is the copy. The sibling libraries and docs were migrated the same
way (code blocks of the docs, the guide and the reference included).

**Scalars are copied; reads of a reference are not changed under it** (0.7.7, issue #183, decision
C900). Code: check.ei (`scalar_copy`, `let_ref`, `let_pat`, `bind_arm`, `check_write`, `sees_error`);
`audit-refs` is removed (`check_audit`, `audit_hits`, the `Refs.audit` flag, compiler/tests/audit).

- **Scalars.** `scalar_copy(ty)`: an integer, a float, a `bool`, a `str`, `()` or an enum none of whose
  variants has fields (and no own Drop). A `let x = place` and a `let mut x = place` of such a type are a
  local initialised with `S_READ` of the place, not a reference: `let start = i; i += 1` leaves `start`
  alone, and `let mut left = c.bits` of a read-only `c` is no E0307 (the case of eider-http's
  `Cidr`). The read-only bindings of a pattern of a place (`let (a, b) = pair`, `Pending(n)`) copy a scalar
  the same way (`let_pat`, `bind_arm`); a `mut x` pattern binding stays an alias into the place, the only
  way to change an enum's payload in place. A type that is not a scalar keeps the reference.
  Why not larger types: a reference to a record or a String saves a copy that matters (a clone is a
  count increment for heap data, but a record of scalars is a memcpy per `let`), and the rule below
  makes the reference safe. A `u8` is a scalar; there is no `char` type.
- **No write under a live reference.** `check_write` (the backward liveness of the protection rule)
  also refuses a write that does not free anything: a write to P while a live read-only reference to R is
  used later, when P and R overlap (one's path is a prefix of the other's, any two indices equal;
  `overlaps`). E0308 with the message "can't assign to `p.name` while `n` refers to `p.name` (bound
  on line 5)" (`refers to` where the write only changes what the reference names; `refers into it` stays for
  the writes that free or move what it points into, as before), the help "`n` is used after this write and
  would see the new value; use it before the write, or bind a copy with `.copy()`" and the `.copy()` fix
  at the binding (none in a generic body or for a type without Copy). Mutable aliases (`let mut`, `mut`
  patterns) are not references for this check, but a write through one is a write to the place, so a
  read-only reference to it that is used later is overlapped by it. Not noted, as before: `swap`
  (no memory is freed or moved) and writes to temporaries.
- **Live** is the protection rule's: until the last use on any path, loops to a fixed point,
  `break`/`continue`/`return`/`panic` cut paths. A closure that captures the reference uses it where
  the closure is made (the capture is a copy); `for x in r` uses `r` where the loop starts (it iterates a
  snapshot); a `match` on a place uses the scrutinee's references in the arms that use their bindings.
  Shadowing is E0305 in the same scope, so an inner scope's binding is another reference. Inout arguments:
  `f(inout p)` is a write to `p` (W_INOUT) and is E0308 with a live reference to any part of `p`.
- **Why a compile error and not a copy for the rest.** The protection rule already made references
  into containers sound; the other half of the old design (a reference sees later writes) was a
  silent data bug (eider-tls lost a TLS alert, std/time had `let start = i`, the compiler's own
  `P.in_ret` was read as a snapshot but read as the field: `let in_ret = p.in_ret; p.in_ret = false`
  made `-> fn() uses io` a type with capabilities, against C642 and docs/site/reference/grammar.md; the
  scalar copy fixed that with no change to parse.ei, and tests/checks/fail/e0401_fn_caps_mismatch.ei
  now writes the type in parentheses).
- **Cost.** Index equality makes `let o = orders[i]` ... `orders[j].qty += 1` ... `use(o)` an error
  even when `i != j`; the fix is `.copy()` or reading `o` first (tests/bench/refs.ei now writes to
  another List). In the repository: 3 tests that exercised "a reference sees writes" were rewritten
  (compiler/tests/run/refs.ei, tests/run/ref_pointer.ei, tests/bench/refs.ei), 9 compile-fail cases
  that used an `i32` List use a String; no source in compiler/, std, core, packages or the 14 sibling
  libraries needed a change (their tests pass), apart from eider-analyzer's tests/fixtures/codes.ei.
- **Tests.** compiler/tests/run/scalar_copy.ei (`.out`); compiler/tests/check/fail/e0308_sees_* (a
  field, an element, a container, a loop, `inout self`, an `inout` argument, a tuple pattern, a
  `match` scrutinee, a generic body), pass/c87_scalar_copy_ok.ei (scalars, other fields, a closure,
  shadowing, a `for` over the list the body writes, a dead reference);
  tests/checks/{fail/e0308_assign_while_referenced, fail/e0308_inout_while_referenced,
  pass/pass_scalar_let_copies}.ei.

**Exclusivity by field path** (0.7.7, issue #219, decision C901). Code: check.ei (`Bor`, `bor_of`,
`bor_overlap`, `field_path`, `reads`, `read_conflict`, `call_decl`, `call_value`, `trait_method`'s `show`).
E0301 compared the root variables of two places, so `s.d.feed(inout s.pending)` (an `inout` receiver
`s.d` and an `inout` argument of one record `s`) was "borrowed mutably more than once". A borrow is now
the variable and the field names below it, up to the first element (`field_path`; an index or a reflected
field `x.[f]` ends the path, so `xs[0]` and `xs[1]` overlap, as do `s.items[i]` and `s.items[j]`, while
`s.a[0]` and `s.b[0]` do not). Two borrows overlap when the variables are the same and one path is a
prefix of the other (`bor_overlap`). A reference is the whole variable (its path is empty): the place a
reference names is an IR place, not a name path, and the conservative answer needs no mapping. The
messages are the old ones where the paths are empty; with fields they name the places (`` `s.d.tags`
overlaps `s.d`, which is borrowed mutably more than once in this call ``). Soundness: two places with
different first differing field are different memory, also in a record with its own Drop (its fields
live in one shared buffer; the first `inout` makes it unique and the second finds it unique, and a read
only receiver pointer into the old buffer reads the same bytes: copy-on-write copies, it never frees the
old buffer while another owner holds it); the callee cannot reach the record by another path because
values hold no references (E0302) and a closure captures copies. The same check now covers a read-only
**receiver** that is a place of a non-scalar type (`s.d.peek(inout s.d)` was accepted and passed one
location both as `const` and `noalias`). Tests: tests/checks/pass/pass_two_phase_and_fields.ei,
tests/checks/fail/e0301_{overlapping_fields,field_and_whole,same_list_two_elements,field_read_overlaps,receiver_read_overlaps}.ei.

**Two-phase arguments of scalar places** (0.7.7, issue #198, decision C902). Code: check.ei (`call_decl`
and `call_value`: `late`). 0.7.0 evaluated an argument that is a call before the `inout` access ("C8.67"),
0.7.1 an operator ("C8.85"). A *place* argument of a scalar type is now the same: the check cannot decide
before the argument has a type, so the conflict is recorded (`late`) and decided after `expr`: a scalar
(`scalar_copy`) is snapshotted into a temporary (`snap_read`) and is no conflict, so `p.add(p.x)`,
`bump(inout s, s.k)`, `both(inout x, x)` and `f(x, inout x)` compile, and the callee sees the value the
place had before the access began (tests/run: compiler/tests/run/scalar_copy.ei). Why it is sound: the
temporary is written by an `S_COPY` before the call statement, and a scalar parameter is by-value
whatever the ABI. Everything else stays E0301, because a read-only parameter of any other type is a
reference to the caller's place: a String, List, record, tuple or array place, a payload-carrying enum, a
reference (`let o = ...`) to anything, an element of a list beside an `inout` of the list or of another
element, and any read through the same receiver. A full two-phase borrow (a *reservation* of the `inout`
place that allows reads until the call starts) would also accept `p.add(p.name)`; it is unsound here
because the callee receives a reference to `p.name` and a pointer to `p` and sees both, so the read
would have to be copied first, which is what `.copy()` says.

## C8.7: `Ref[T]`

Item 8.7 (docs/design/memory-model.md, "Shared mutable state: `Ref[T]`", rule 4):
the shared mutable handle for one thread. Code: types.ei (T_REF, T_INOUT), check.ei's
"Ref[T]" section (`ref_new`, `ref_method`, `ref_in`, `not_sent`) and `lambda`/`call_value`
(closures with `inout` parameters), parse.ei (`fn(inout T)`, `|inout x|`), ir.ei
(B_REF_*), lower.ei's "Ref[T]" section (`ref_builtin`, `ref_new_glue`, and the Ref cases of
the drop, clone, copy and own glue), core/eider_rt.h (`ei_ref_*`). `compiler/` uses none of
it until the next seed.

**The API** (decision C120):

| Call | Type | Does |
|---|---|---|
| `Ref.new(v)` | `Ref[T]` | a new cell holding v (moved in); the type comes from v or the expected type |
| `r.read(f)` | `f: fn(T) -> R`, result R | runs f on a borrow of the value (no copy) |
| `r.update(f)` | `f: fn(inout T) -> R`, result R | runs f on the value itself; every holder sees the change |
| `r.get()` | T | a copy of the value (copy-on-write: a count, not a deep copy) |
| `r.set(v)` | () | replaces the value (v moved in; the old one dropped) |

```eider
type Ctx = { cache: Ref[Map[String, Answer]], rows: List[Row] }

fn lookup(ctx: Ctx, key: String) -> Option[Answer] { ctx.cache.read(|m| m.get(key)) }
fn remember(ctx: Ctx, key: String, a: Answer) { ctx.cache.update(|inout m| m.insert(key, a)) }
```

R is the closure's result type: from an expression body, or the call's expected type, or
`-> R` written on the closure; a block body with none of those is `()` (so
`r.update(|inout n| { n += 1 })` needs no annotation). `read` and `update` are the charter's
scoped access: nothing the closure is given outlives the call, so no reference into the cell
escapes. `get` and `set` are the two scoped accesses everyone writes by hand
(`read(|v| v)`, `update(|inout v| { v = x })`); they cost the same.

**Sharing.** Binding, passing, storing and capturing a Ref share it: the copies are holders
of one cell, and a change through any is seen by all. `r.copy()` (the `Copy` trait) is a new
Ref holding a copy of the value, when T has Copy (the charter's table: E0601 for a
`Ref[Chan[i32]]`). The value is dropped exactly once, when the last holder goes (a record
with its own Drop inside runs its `drop` then). A Ref has no `==`, order, hash or text (E0401
"`==` needs `Eq`, which Ref[i32] doesn't implement", with a help that says to compare what it
holds inside `read`). Cycles of Refs leak, as the charter says; a lint is 8.15's.

**Run-time conflict check.** A cell keeps an access state: the number of `read`s/`get`s in
progress, or "being updated" while an `update` or `set` runs. Overlaps trap (exit 101, the
usual `eider: runtime error: ... (file:line)`, line = the access that conflicts):

| In progress | `read`, `get`, `.copy()` | `update`, `set` |
|---|---|---|
| nothing | ok | ok |
| reads | ok (nested reads of one Ref are fine) | `Ref updated while it is being read` |
| an update | `Ref read while it is being updated` | `Ref updated while it is already being updated` |

This is Rust's `RefCell` rule, and the only one that keeps `update`'s `inout T` exclusive: a
read during an update would see the value half-changed, an update during a read would
change (or free, `l.clear()`) what the reader is looking at. Different Refs never conflict,
so `p.update(|inout x| { x += q.read(|y| y) })` is fine. A trap inside a test block leaves
the state set, as it leaves a Mutex locked (core/RUNTIME.md, "The test hook").

**Not sendable** (**E0411**, new): a Ref is counted without atomics and accessed without a
lock, so it can't reach another thread. The checker rejects, wherever the type is written
or inferred, a `Task[T]`, `Mutex[T]` or `Chan[T]` whose T holds a Ref anywhere in its parts
(records, enums, tuples, arrays, List, Map, Box: "Mutex can't hold State (its part
Ref[List[i32]]): a Ref is shared without a lock, so it can't cross to another thread", help:
"state that threads share goes in a `Mutex[T]` holding the value itself, not a Ref of it"), a
`Mutex.new` of such a value, a spawned closure returning one, and a closure written at
`spawn(...)` that captures a variable holding one. A fn value's type doesn't show its
captures, so a closure stored first and spawned later, or put in a `Mutex[fn() -> T]`, is
caught at run time instead: the glue that makes a value its own before it crosses a thread
(`own_`, C8.1) traps "a Ref can't be sent to another thread" when it meets a Ref. Mutex is the
cross-thread tool, with the same scoped shape.

**Closures with `inout` parameters.** `update` needs a closure that changes its argument, so
fn types and closures gain `inout` parameters (the charter's "closures change captured state
only through their own `inout` parameters or a `Ref`"):

- `fn(inout T, U) -> R` is a fn type whose first parameter is passed by reference
  (types.ei T_INOUT wraps the parameter type in the fn type's parameter list only);
  `|inout x| ...` and `|inout x: T| ...` declare such a parameter. Where the expected fn type
  is known, the closure must say `inout` exactly where it does (**E0304** "closure parameter
  `x` is `inout` here; write `|inout ...|`", with a fix, and the reverse).
- Calling a fn value with an `inout` parameter takes `inout place` there, as a named
  function does: E0304 with the fix when it is missing, E0303 for a read-only place, E0301
  for the same variable twice or read by another argument. The write counts for the
  protection rule (S_CALLV now notes its place arguments).
- In C the parameter is a pointer (`T *`), in the fn value's `call` and in the closure body,
  which accesses it like a named function's `inout` parameter.
- A named function with `inout` parameters is a fn value too (#3, 0.10.0): its type as a
  value has `inout` where the function does, the thunk of S_FNREF passes the pointers on,
  and a mismatch with the expected fn type is E0401. (Before 0.10.0 it was E0304.)

**Lowering.** `Ref[T]` is `struct tr_<h> { struct tr_<h>_c *p; }`; p points at a shared
buffer of the core (core/RUNTIME.md, "Shared buffers": the holder count in the header, not
atomic) holding `struct tr_<h>_c { int64_t st; T v; }`. A copy is `ei_buf_inc`, a drop
`ei_buf_dec` and, at zero, the value's drop and `ei_buf_free`: the same cost as a Box, and no
atomics. Each access is inline C, no call:

```c
{ ei_ref_update_begin(&(r).p->st, 7); f.call(f.env, &(r).p->v); ei_ref_update_end(&(r).p->st); }
```

with `ei_ref_read_begin/end` (st counts reads) and `ei_ref_update_begin/end` (st = -1)
inline in eider_rt.h: one compare and an increment around the closure call. `set` drops
the old value after the access ends (its drop may use the Ref). `.copy()` is a `copy_` glue
that reads the value into a new cell. Nothing changes for a program without a Ref: no glue,
no runtime code is reached, and the C of every existing test, example and benchmark and of
eiderc itself is byte-identical (only the tests that print the error-code list change).

**Codes.** New: E0411. Messages of existing codes: E0304 (closure parameters and arguments,
above), E0306 (labels, "C8.22"), E0115 for an unknown method of a Ref lists its four.

**Syntax changes** (for the tree-sitter grammar): `function_type` parameters may start with
`inout`; `closure_parameter` may start with `inout`. `Ref` is a built-in generic type name
like `Box`.

**Tests.** Run: compiler/tests/run/refs_shared.ei (sharing, read/update/get/set, update's
result, `.copy()`, a record of Refs threaded by value, Lists and Strings in Refs, Drop once
at the last holder through a Ref log, nested access of different Refs and nested reads of
one, a graph of Refs, a List of Refs, closures with `inout` parameters called directly,
through a fn type and through a function; hand-checked .out, leak-free, sanitizers);
refs_conflict.ei and refs_conflict_{update,set,get,read}.ei (each overlap traps with its
message and line; the oracle records them). Compile-fail (compiler/tests/check/fail):
`e0411_mutex_of_ref`, `e0411_mutex_new_ref`, `e0411_chan_record_ref`,
`e0411_task_result_ref`, `e0411_spawn_captures_ref`, `e0304_closure_param_inout`,
`e0304_closure_param_not_inout`, `e0304_closure_arg_needs_inout`,
`e0303_closure_inout_read_only`, `e0301_closure_inout_twice`, `e0401_ref_equality`,
`e0401_ref_print`, `e0401_ref_update_type`, `e0401_ref_new_unit`, `e0401_ref_set_type`,
`e0115_ref_unknown_method`, `e0601_ref_copy_chan`; tests/checks/fail/e0411_ref_in_mutex.

**Benchmarks** (C8.7 to C8.25 together; `REPS=15 sh scripts/bench.sh target/eiderc-next
target/eiderc:target/before`, before = the seed at be17f87 with its core, gcc -O2, median wall
time): list_copies 3 / 3 ms, state 3 / 4 ms, str_append 4 / 4 ms (the generated C of every
benchmark is byte-identical, so these differ by noise only), eiderc `emit-c
compiler/main.ei` (22,356 lines) 200 / 197 ms.

**Remaining.** A named function with `inout` parameters as a fn value; `Ref` across the C
and WebAssembly export boundary (E0803/E0806 as for other handles); a cycle lint (8.15).

## C8.16: the seed bugs std found

Wave 4, item 8.16: the four bugs docs/std.md ("Compiler bugs found") reported against the
seed, each with a regression test. Code: lower.ei (`op`, `put_line`, `files_table`,
`shown_name`), check.ei (`name_fits`, `trap_file`), resolve.ei (`shown_path`), ir.ei
(`Fn.file`, `Ir.files`), core/eider_rt.{h,c} and core/wasm/eider_rt.c (`ei_set_files`).

1. **`()` read out of a payload.** A `()` local has no C variable (it is never declared or
   assigned), but an operand naming one was still printed as the variable, so a generic
   `T = ()` read out of a payload in a match arm (`Ok(v) => Ok(v)`) referred to an undeclared
   `lN`. An operand of type `()` or `!` now lowers to `0`, as the `()` literal does.
   Test: compiler/tests/run/bug_unit_generic.ei (generic match arms, `if let`, nested
   instances with `()` in either parameter).
2. **A type name in a generic signature matches only its type.** When a call's argument was
   unified with a parameter type written with type parameters (`Result[T, E]`), a name that
   isn't a type parameter (`E`) matched any type, so `plain(Ok(1): Result[i32, String])` was
   accepted and the C didn't compile. `unify_ast` now asks `name_fits`: a built-in type name
   must be that type, a non-generic record or enum must be that record or enum; a name that
   names nothing concrete there (`Self`, an unknown name, reported elsewhere) still fits
   anything. The error is the existing **E0401** "argument of type Result[i32, String] doesn't
   match parameter type `Result[T, E]`" (no new code: it is the mismatch E0401 already
   reports for the other shapes). The same function matches impl targets, so the parity
   quirk "a name in an impl target matches every type" is fixed with it: `impl Area for Sq`
   meets `T: Area` only for Sq (a call `total(5)` is now E0601 "type i32 doesn't implement
   trait `Area`" at the call, where it was E0115 inside the instance), and `impl W[i32]`'s
   methods apply to W[i32] only (E0115 on `W(true).twice()`). Tests:
   `e0401_generic_record_name`, `e0601_bound_name_target`, `e0601_bound_unmet_impl` (was
   e0115_bound_unmet_impl), `e0115_impl_args_name`; the two compile-pass tests that
   recorded the quirk (`s1_quirk_impl_concrete_args`, `s1_trait_quirk_name_target`) are gone.
3. **Traps name their own file.** The runtime knew one file (`ei_set_file`, the entry's), so
   a trap in an imported module named the entry file with the module's line. Every IR
   function now records its module (`ir.Fn.file`, set from the checker's module), and in a
   function of an imported module lowering passes the runtime `f * 2^20 + line` instead of
   the line (`put_line`), where f is the module's index. Generated `main` (and test `main`,
   and each exported library entry point) hands the runtime a table of file names after
   `ei_set_file` (`static const char *const ei_files[] = { 0, "lib/geo.ei", ... }`,
   `ei_set_files(ei_files, n)`), emitted only when some imported module has a trap line, so
   single-file programs get the C they had. `ei_trap` decodes the index; a line without one
   (and anything a program built by an older compiler passes) names the entry file as before,
   so core stays compatible with the seed. Names (`resolve.shown_path`) carry no machine
   path: a module of a package, found under the package's directory, is `<package>/<path in
   it>` (`std/testing.ei`, `core/prelude.ei`, `geo/util.ei`: std and core are packages), else
   a file under the toolchain root is relative to it, and anything else is the path
   diagnostics use (relative to the entry's directory). Limits:
   2047 modules and 2^20 lines per module; past them a trap names the entry file. Tests:
   compiler/tests/run/trap_module.ei (run: the module's panic), modules.ei's test of a
   module's failing test block (`lib/geo.ei:46`), tests/std/atomic_overflow (an overflow in
   std/atomic.ei; its seed output stays in .out, this compiler's is the new .next.out, which
   test-compiler.sh's meaning leg reads until the next seed), and the comptime cases below.
4. **Printing spells Eider names.** Derived Show (and `print` of a unit enum, `main`'s `Err`)
   printed a type or variant of an imported module by its C-level key (`stream__TimedOut`,
   `geo__South`). It now prints the name as its own module writes it (`TimedOut`, `South`;
   `shown_name`), as it always did for the entry module's types: printing is the value, not
   where it was declared (decision C61). Test: compiler/tests/run/bug_show_module.ei
   (variants with and without payloads, records, Lists, generics, Option and Result of them,
   `to_string`).

**Oracle changes** (`BLESS=1`, reviewed): compiler/tests/run/modules.run prints `South`,
`West`, `North`, `East` (was `geo__South` ...); modules.test names `compiler/tests/run/lib/
geo.ei:46` (was the entry's `modules.ei:46`); the comptime evaluator's trap in an imported
module names that module (e0807_comptime_mod_trap: `(compiler/tests/check/fail/../lib/
ct_trap.ei:2)`, was `(program:2)`) and a trap in the prelude names it (e0807_comptime_unwrap:
`(core/prelude.ei:26)`, was `(program:26)`); compiler/tests/pkgs/app/main.out prints `High`,
`Foot`, `Edge` (was `base__High` ...); the compile-fail runner output follows the renamed,
added and removed cases above. Nothing else changed.

## C8.17: string escapes

Wave 4, item 8.17 (docs/std.md "Needs the compiler", docs/services.md N2). Code: lex.ei
(`string`, `hex_escape`, `unicode_escape`, `utf8_push`, and the join in `run`).

**Escapes** in string literals, besides `\n`, `\t`, `\"` and `\\`:

| Escape | Means | Refused (E0001, at the backslash) |
|---|---|---|
| `\r` | carriage return (13) | |
| `\xNN` | the ASCII character NN: exactly two hex digits, either case, 01 to 7f | fewer than two digits; 80 to ff ("write a non-ASCII character as `\u{...}`"); 00 |
| `\u{H...}` | the Unicode scalar value H (one to six hex digits), UTF-8 encoded | no braces, no or more than six digits, a surrogate (d800 to dfff), above 10ffff, 0 |
| `\0` | | always: "a string can't contain NUL" |

NUL is refused in every spelling (`\0`, `\x00`, `\u{0}`) because a `str` is a NUL-terminated
C string (its length is `strlen`) and a String is UTF-8 text without NUL (std/strings and
`String.from_bytes` rely on it): a NUL would silently cut the text. Bytes that include 0
belong in a `List[u8]` (decision C60). `\xNN` stops at 7f for the same reason a String is
always valid UTF-8: a lone byte above 7f isn't (Rust's rule too).

**Adjacent literals** separated only by spaces on one line are one literal (`"GET / HTTP/1.1\r\n"
"Host: x\r\n"` is one token): it was a syntax error before, so no program changes meaning.
Literals on different lines are not joined: a string literal statement followed by another
on the next line is valid today (the last is the block's value), so joining across lines
would change programs; a continuation rule (inside parentheses, or a leading operator) is
left for a later decision.

**Syntax changes** (for the tree-sitter grammar, a separate repository): in the string
token, the escape alternatives become `\\[nrt"\\]`, `\\x[0-7][0-9a-fA-F]` and
`\\u\{[0-9a-fA-F]{1,6}\}` (`\0` stays an error); the grammar's string node may repeat
(`string: $ => repeat1($._string_literal)` on one line), or keep one literal per node and
leave joining to the compiler.

**Tests.** Run: compiler/tests/run/escapes.ei (`\r\n`, `\x41\x7f\x1b`, `\u{...}` of one to four
UTF-8 bytes up to 10FFFF, joined literals, a String built from joined literals, escaped
backslashes; hand-checked .out); lexer: compiler/tests/lex/escape_*.ei (each refusal, with
its position; the oracle records them) and compiler/tests/lex_ok/escapes.ei (the tokens: one
literal for three joined ones, two for literals on two lines). No oracle file changed.

## C8.18: type aliases

Wave 4, item 8.18 (docs/services.md N1). Code: parse.ei (`type_decl`), ast.ei (IType's `g`),
check.ei's "Type aliases" section (`alias_ty`, `alias_of`, `unify_alias`; pass 1 and 2 of
`run`, `resolve_ty`, `unify_ast`, `register_impl`), dump.ei.

`type Name = <type>` and `type Name[T, ...] = <type>` (any type but a record body `{...}`
or variants `| ...`, which keep their meaning) declare an alias: another name for the type,
not a new type. It is **transparent**: `type Id = u64` makes `Id` and `u64` the same type
everywhere (assignable both ways, the same methods, the same C), and a mismatch names the
type itself ("expected i32, found u64"). A generic alias is resolved at each use with its
parameters bound to the use's arguments (`type Table[T] = List[(String, T)]`); in a generic
signature its arguments take part in inference like any type's (`fn second[T](p: Pair[T])`
infers T from a `(i32, i32)`). `pub type` exports an alias like any type (E0801 for a
private one used from another module); it may name private types of its module (as a pub
function's signature may). Rules, each the simplest sound one (decision C62):

- An alias names a type only: it is not a constructor (`Pt(1)` for `type Pt = Point` is
  "unknown function"), it brings no variant names, and an `impl` can't name it (**E0111**
  "`Pt` is a type alias; an impl names the type itself": methods belong to the type).
- A non-generic alias's type is checked at its declaration (an unknown type in it is E0111
  there, in its own file); a generic one where it is used, like a generic type's fields.
- An alias can't refer to itself, directly or through other aliases (`type A = List[A]`,
  E0111 "type alias `A` refers to itself", with the help that a recursive type needs a record
  or an enum); recursion through a record or enum is fine.
- Type declarations still take no bounds, so `type M[K, V] = Map[K, List[V]]` is checked where
  it is applied (a key type parameter of a generic function needs `K: Hash + Eq` as for
  `Map` itself, E0605).

**Syntax changes** (for the tree-sitter grammar): `type_item` gains an alternative
`'type' name generics? '=' type` where `type` doesn't start with `{` or `|`. `type A = X | Y`
(an enum missing its first `|`) stays the E0001 "expected `|`" it was.

**Tests.** Run: compiler/tests/run/aliases.ei with lib/handlers.ei (scalar, tuple, List,
fn and Option aliases, generic aliases with one and two parameters, an alias inside a record
field, pub aliases and a generic alias of another module, a private alias in a pub
signature; hand-checked .out). Compile-fail (compiler/tests/check/fail): `e0111_alias_cycle`,
`e0111_alias_mutual_cycle`, `e0111_alias_needs_args`, `e0111_alias_unknown_target`,
`e0111_alias_impl_target`, `e0107_alias_duplicate`, `e0801_alias_private` (with
lib/alias_lib.ei), `e0401_alias_transparent`, `e0401_alias_generic_arg`. Parse:
compiler/tests/parse_ok/aliases.ei. compiler/tests/parse/enum_missing_pipe.ei became
`type A = X | Y` (same error, same position; `type A = X` is now an alias).

## C8.19: calling a function stored in a field

Wave 4, item 8.19 (docs/services.md N10). `x.f(args)` where x's type has a field `f` holding a
function calls it; this was already accepted (since S3, `method_call_in`), so the item is the
rule for a name that is both a field and a method, now stated and made consistent:

**A method wins.** `x.f(...)` is the method f when x's type has one: its own (an `impl`,
inherent or of a trait, that applies to the type), a built-in method, or a method of a
language trait the type has, derived ones included (`copy`, `eq`, `compare`, `hash`, `show`,
`to_string`). Only when there is none is a field f of function type called. The field of a
clashing name is called through a binding: `let h = x.f; h(args)` (decision C63). Before,
a derived trait method lost to a field of its name (`x.copy()` called a field `copy`), the
one inconsistency, now fixed; nothing in the repository relied on it. A field that isn't a
function stays E0115 ("type R has no method `v`"). Methods winning keeps every existing call
meaning what it meant (fields could already be named like methods, e.g. a `len` field with a
`len()` method), and a field never changes what a method call resolves to.

Test: compiler/tests/run/fn_fields.ei (a handler field of an alias type called from a method
and through a List element, a generic record's fn field, a field and a method of one name, a
field named like the derived `copy`; hand-checked .out).

## C8.20: iterating a Map

Wave 4, item 8.20 (docs/std.md "Iterating a Map", docs/services.md N9). Code: check.ei
(`for_each`, `for_pat`, `map_list_type`, `heap_method`'s Map part), parse.ei (`for (...)`),
ir.ei (B_MAP_KEYS, B_MAP_VALUES, B_MAP_ENTRIES), lower.ei (`map_lists`).

- `m.keys() -> List[K]`, `m.values() -> List[V]` and `m.entries() -> List[(K, V)]` are built-in
  Map methods: new Lists of copies (copy-on-write shares for heap data, so O(n) small copies).
- `for (k, v) in m` and `for e in m` (e a `(K, V)` tuple) iterate the pairs. The loop runs over
  `m.entries()` taken before it starts (owned by the loop, dropped after it, on every exit),
  so the body may insert into or remove from `m` and the loop still sees each pair from
  before exactly once (value semantics; a live view would make every resize during the loop
  an E0308).
- **Lists too** (C303, #81). `for x in xs` over a List runs over a snapshot of `xs` taken
  before the loop, like an array (copied) and a Map (its entries): the loop owns a share of
  the List (`take`, a copy-on-write count), reads its length and elements from that share,
  and drops it after the loop on every exit. A write, push, pop or clear of `xs` in the body
  changes `xs` (the first one un-shares it: one copy per loop that writes, none otherwise)
  and not what the loop walks. Before, the loop read the List place again at each
  iteration, so it saw later elements written and visited elements pushed (the language
  reference described that, while "C8.4"'s Iter said the loop runs on a copy); the snapshot is what the
  memory model's value semantics and the two other sequences mean, and a protection rule
  (no invalidating write to a List while it is walked) would have made every such push an
  E0308. A `for` over a reference now uses the reference once, at the start (the protection
  rule no longer keeps it alive through the loop). The audit for code that relied on the
  old behaviour (every write to the walked List inside the body, through a temporary
  audit-refs variant over every .ei file here and in the sibling repositories) found none
  outside compiler/tests/audit/loop.ei, whose finding is gone (C303). Tests:
  compiler/tests/run/for_snapshot.ei (element writes, push, pop, clear, an `inout` argument,
  a reference, a mutable alias, a List of records with break and continue, nested loops over
  one List; hand-checked .out, leak-free, sanitizers). The IR and C of a loop over a List
  place gain the share and its drop.
- `for` takes any irrefutable pattern, over every sequence (`for (n, (name, on)) in pairs`,
  `for (mut n, _) in ps`): each binding owns a copy of its part, as a `for` variable does
  (C8.6); a pattern that can fail is **E0101** "refutable pattern in `for`", a wrong shape
  the pattern errors `let` gives (E0410 ...).

**Order.** All four walk the slots in index order, so they agree with each other and with
`print` of the Map. The slot of a key depends only on its hash and the Map's insertion and
removal history, and hashing is unseeded today (`ei_hash_u64`, FNV-1a for text; C8.4), so the
order is the same on every run, build and platform for the same history (tests can pin it). It
is not sorted, and it is not insertion order. When Maps get a per-process random seed (the
C6 hardening, seeded SipHash: docs/std.md "Next"), the order will differ from run to run:
code that needs a stable order sorts the keys (std/sort), as compiler/tests/run/map_iter.ei
does, and nothing in the language promises more than "each pair once, in one order shared by
keys/values/entries/for/print of the same Map value" (decision C64).

`keys`, `values` and `entries` become built-in names, so an `impl Map[...]` method with one of
those names is E0116, as for `len` or `get` (no program in the repository has one).

**Syntax changes** (for the tree-sitter grammar): `for_statement` takes a pattern in
parentheses where it took a name: `'for' (identifier | tuple_pattern) 'in' expression block`.

**Tests.** Run: compiler/tests/run/map_iter.ei (`for (k, v)`, `for e`, the three methods and
their common order, a body that removes and inserts, an empty Map, Maps of records, tuple
patterns over a List, nested and with `mut`; hand-checked .out, leak-free, sanitizers).
Compile-fail: `e0101_for_refutable`, `e0410_for_pattern_shape`, `e0405_map_keys_args`,
`e0116_impl_map_keys`; e0401_heap_for_map (a Map wasn't iterable) became
`e0401_heap_for_box`. The `for` E0401 help now lists a Map: "iterate over a List, an array, a
Map, a range ..." (oracle: the three cases with that help).

## C8.15: take and replace

Wave 4, the `take`/`replace` part of item 8.15 (C8.6 "Choices the charter left open": the
successor of `var` for values without Copy; `var` itself was removed in 0.7.5). Code: check.ei (`take_replace`, reached from
`method_call_in`).

- `x.replace(v) -> T` moves the value out of the place x (a variable, field or element: no
  copy, not even a copy-on-write share) and moves v in; the result is the old value. Any
  type, including types without Copy (a record holding a Chan or a Task) and type parameters
  (`fn swap_out[T](inout slot: T, v: T) -> T { slot.replace(v) }`).
- `x.take() -> T` is `x.replace(empty)` for the types with an empty value: String (`""`),
  List and Map (empty), Option (`None`). On any other type it is E0115 "type P has no method
  `take`", with the help that names the four and `replace`. (C8.23 widened it to every type
  with a `Default`; on a type parameter it needs `T: Default`.)
- They are methods of every type that has no method of that name: a type's own `take` or
  `replace` (std/stream's BufReader has a `take`) wins, as C8.19 decides for every method
  name. They are not free functions, because `take` and `replace` are common function names
  (compiler/tests name functions `take` in entry files, where a built-in function name is
  reserved).
- x must be a writable place: a read-only binding is E0303 as for any write (`cannot modify
  `s``), a fresh value is E0303 "`List[i32].take` needs a place to move the value out of".
  The write is an assignment for the protection rule (E0308 while a reference points into
  x, compiler/tests/check/fail/e0308_take_while_referenced.ei).
- IR: `old := S_MOVE x; S_STORE x := new` (no S_DROP: the old value moved out, so nothing is
  dropped or copied); lowering un-shares the containers on x's path first, as for any write,
  so taking from a copy-on-write share leaves the other holder intact.

The pattern `let k = t.kids; t.kids = List.new()` that needed `var` (a copy) is now `let k =
t.kids.take()`. After the seed learned take/replace, std's 106 `var`s (none were left in
packages/ or examples/) moved to `let mut` with `take`/`replace` or `.copy()` case by case
(decision C100); 6 remain, shares of generic or Copy-less values out of read-only parameters
(std/sort's `var a = xs`, std/task's `var t = s` in its Lock closures).

Tests: compiler/tests/run/take_replace.ei (a List field of a recursive record, a String, a
Chan inside a List element, an `inout self` method, Option, Map, an integer, an own `take`
winning, a generic `replace` through `inout`, copy-on-write independence; hand-checked .out,
leak-free, sanitizers); compile-fail `e0115_take_no_empty`, `e0303_take_fresh`,
`e0303_replace_read_only`, `e0401_replace_type`, `e0308_take_while_referenced`.

## C8.21: error conversion for `?`

Wave 4, item 8.21 (roadmap P0.6, its compiler part; docs/std.md "Error conversions for `?`").
Code: core/prelude.ei (`trait From`), parse.ei (`impl_decl`), check.ei's "Error conversion"
section (`register_from`, `find_from`, `from_instance`, `from_call`) and `try_op`,
`instantiate` (instance names).

**The trait.** The prelude ends with `trait From { fn from(value: Source) -> Self }` (after
the operation traits, so no recorded prelude position moves; `Source` is a placeholder read
off each impl, as `Iter`'s `Item` is). It is the one trait that takes a type argument in an
impl: `impl From[E1] for E2 { fn from(value: E1) -> E2 { ... } }` (`-> Self` too; generic:
`impl[T] From[T] for Tagged[T]`). A target may convert from any number of sources, one impl
per source (E0107 for a second). As for the operation traits (C8.4):

- the orphan rule: only the package that defines the target implements `From` for it
  (**E0604**, "only the package that defines `String` can implement `From` for it"); the
  source may be any type;
- the method is exactly `fn from(value: Source) -> Target` (**E0602** otherwise, saying the
  expected signature), and it declares no capabilities (E0602 "`from` can't declare
  capabilities": `?` converts wherever it is written, as C8.4's `drop` runs wherever its
  value goes);
- `impl From for X` without the source is **E0603**; type arguments on any other trait are
  E0603 "trait `Show` takes no type arguments";
- a program whose entry module defines its own `From` trait shadows the prelude's (C8.4).

**`?`.** In a function returning `Result[T2, E2]`, `x?` on a `Result[T1, E1]` with E1 not E2
returns `Err(E2.from(e))` when some impl converts E1 into E2 (its type parameters bound by
both); the error value is moved out, borrowed by `from`, then dropped. Without one it stays
E0401 "`?` can't convert the error type A into B", which now has the help "implement
`From[A]` for B (in its package), or convert with `match`" when B is a record or enum (no
recorded case has one). Option's `?` is unchanged.

**Calls.** `E2.from(x)` checks x first and picks the impl whose source fits x's type (and the
expected type, for a generic target); none is E0401 "`E` has no `From` conversion from bool".
`from` is not an ordinary method of E2 (it isn't in the method table, so several impls never
clash), and its instances are named by source (`AppError.from[IoError]`).

No `Into`, no blanket conversions (`impl[T] From[T] for T`), no `Error` trait or context
chains yet: those are the std half of P0.6 (decision C66).

**Tests.** Run: compiler/tests/run/from_try.ei (two sources into one enum, `?` through both in
one function, no conversion when the types agree, explicit `AppError.from(...)` choosing by
argument, a generic target `Tagged[T]`; hand-checked .out, leak-free, sanitizers).
Compile-fail: `e0604_from_orphan`, `e0602_from_signature`, `e0602_from_caps`,
`e0603_from_no_source`, `e0603_trait_type_args`, `e0107_from_twice`, `e0401_from_call_no_impl`,
`e0401_try_no_from`. Oracle: the IDE goldens' prelude symbol count (90 to 93: the trait, its
method and its parameter), and compiler/tests/parse/impl_trait_not_name.ei, which named
`List[i32]` as a trait and now uses a tuple (`impl (i32, i32) for A`; same error, column 21)
since a generic trait name parses.

## C8.22: `while let` and labeled loops

Wave 4, item 8.22, first half (labeled loops below). `while let PAT = EXPR { body }` runs the body while EXPR (checked
again before each iteration) matches PAT, with PAT's bindings in scope; `break` and
`continue` are the loop's. Like `if let`, it is sugar the parser expands (parse.ei
`while_let`): `while true { match EXPR { PAT => { body } _ => { break } } }`, so the checker,
the protection rule, drops and lowering need nothing new, and a scrutinee that is a place
binds references into it as `match` does (C8.6). A value that doesn't match is consumed
like any match scrutinee (`while let Some((1, s)) = xs.pop()` drops the first pair that
isn't `(1, _)`).

**Syntax changes** (for the tree-sitter grammar): `while_statement` gains `'while' 'let'
pattern '=' expression block`.

Tests: compiler/tests/run/while_let.ei (popping a stack, `continue` and `break`, walking a
linked list through a Box, a refutable tuple pattern inside Some; hand-checked .out,
leak-free, sanitizers); parse: compiler/tests/parse_ok/while_let.ei (the expansion).

**Labeled loops** (the second half; decision C124). A `for` or `while` (also `while let`)
may be labeled with a name and a colon before its keyword; `break name` and `continue name`
leave or continue that loop from anywhere inside it, nested loops included:

```eider
rows: for i in 0..grid.len() {
    for j in 0..grid[i].len() {
        if grid[i][j] == want {
            found = Some((i, j))
            break rows
        }
        if grid[i][j] < 0 { continue rows }
    }
}
```

- **Syntax.** Go's and Zig's shape, not Rust's `'outer`: a label is an ordinary identifier, so
  the lexer needs no new token. `name: for` / `name: while` at the start of a statement is a
  label exactly when an identifier, a `:` and the keyword `for` or `while` follow each other
  (no statement could start that way before, so every valid program keeps its meaning);
  `break name` / `continue name` take the identifier on the same line (before, an
  identifier after `break` was a syntax error). Labels are their own namespace: a variable
  may have a label's name.
- **Rules.** The label must be one of an enclosing loop of the same function: otherwise
  E0306 "no enclosing loop is labeled `x`" (at the label; a closure is a function, so a
  closure's body can't leave a loop around the closure: E0306 as for a plain `break` there).
  A loop can't reuse the label of a loop around it (E0107 "label `outer` is already the label
  of an enclosing loop"); loops that don't enclose each other may share one. An unused label
  is fine. Without a label, `break`/`continue` are the innermost loop's, as before.
- **Drops.** A labeled exit drops everything the loops it leaves own, innermost first (the
  frames from the target loop's base), as `return` does for the function.
- **Checker.** `loop_labels` runs in step with `loop_bases`; `loop_exit` finds the target
  and emits S_BREAK/S_CONTINUE with `a` = how many loops it leaves besides the innermost
  (0 for every unlabeled exit and for a label naming the innermost loop, so the IR of every
  existing program is unchanged). The protection rule's liveness (`lv_block`, `lv_loop`)
  carries a stack of the live sets at each enclosing loop's `break` and `continue`, so a
  labeled exit continues where it really goes (compiler/tests/check/pass/
  c822_label_liveness.ei is accepted only because of that).
- **Lowering.** A loop that a nested loop continues gets the step label it already had for
  `continue` (`s<n>:` before its step; also when its step is empty), and the nested
  `continue name` is `goto s<n>`; a loop that a nested loop breaks out of gets a label right
  after it (`b<n>:;`) and the nested `break name` is `goto b<n>`. Labels are numbered per
  function; loops without labeled exits are emitted as before (`exits_to`).

**Syntax changes** (for the tree-sitter grammar): `labeled_statement: identifier ':'
(for_statement | while_statement)`; `break_statement` and `continue_statement` take an
optional `identifier`.

Tests: compiler/tests/run/labels.ei (`break` out of two loops in a search, `continue` of a
range loop and of a `while` (no step) from a nested loop, three levels with exits to the
middle and outer loops, a labeled `while let`, owned values in the loops left; hand-checked
.out, leak-free, sanitizers); compile-fail `e0306_unknown_label`, `e0306_label_of_sibling`,
`e0306_label_across_closure`, `e0107_label_shadowed`, `e0308_label_continue_inner`
(compiler/tests/check/fail) and tests/checks/fail/e0306_unknown_label; pass
`c822_label_reused`, `c822_label_liveness`; parse: compiler/tests/parse_ok/labels.ei.

## C8.23: `Default`

Wave 5 (roadmap "Default/From/Into/Error"; the successor C8.15 left for `take`). Code:
core/prelude.ei (`trait Default`), check.ei's "Operation traits" (TR_DEFAULT,
`lacks_default`), `take_replace`, `default_op`, `default_call`, `static_head_ty` and the
type-parameter branch of `method_call_in`; ir.ei (B_DEFAULT); lower.ei's "Default" section
(`default_expr`, `default_glue`).

**The trait.** The prelude ends with `trait Default { fn default() -> Self }` (after
`From`, so no recorded prelude position moves). It is the eighth operation trait (C8.4's
machinery: derived when the parts have it, an own impl replaces the derived one everywhere,
the orphan rule E0604, the exact signature E0602, a program's own `trait Default` shadows
it), and the only one whose method is an associated function (no `self`):

| Type | Default |
|---|---|
| integers, bool | `0`, `false` |
| str, String | `""` |
| `()` | `()` |
| List, Map | empty, whatever they hold |
| Option | `None`, whatever it holds |
| records | derived when every field has one: each field's default |
| tuples, arrays, Box | derived from the parts |
| other enums, Result | only an own `impl Default for E` (which variant is the default is a choice) |
| a record with its own Drop | only an own impl (a resource isn't made from nothing) |
| fn values, Task, Mutex, Chan, Ref | none |

**Calls.** `T.default()` with `T` a type name: `Config.default()`, `i32.default()`,
`Level.default()` (an own impl), and a generic type when the expected type gives its
arguments (`let xs: List[i32] = List.default()`; E0409 otherwise). In a generic body,
`T.default()` on a type parameter T needs `T: Default` (E0605 with the fix that adds the
bound), and a call of a function with that bound needs a type that has it (E0601 "type
Chan[i32] doesn't implement trait `Default` (required by `fresh`)"). A type without it is
E0601 at the call, naming the part that lacks it. `x.default()` is no call (E0115), as for
any associated function. This also makes associated functions of type parameters callable in
general: `T.make()` in a body generic over T calls the `make` of the type T stands for
(found the way `Type.make()` is), where it was E0110 "unknown name `T`" before.

**`take`.** `x.take()` is `x.replace(T.default())` for every type with a Default (decision
C126): it was String, List, Map and Option only. Those four keep exactly the IR and C they
had; the other types get their default from B_DEFAULT or their own `default`. On a type
without one it stays E0115, with the help "`take()` leaves the type's `Default` value
behind (...), and this type has none; implement `Default` for it, or use `x.replace(v)`".
On a type parameter it needs `T: Default` (E0605): before, `take` in a generic body
compiled for the instances whose type had an empty value and failed inside the others (the
hole C8.15 noted); now the body states the bound.

**Lowering.** `default_expr` writes the built-in defaults inline (`0`, `false`, `""`,
`ei_str_from("")`, `(T){0}` for an empty List or Map, the None literal), calls an own impl,
and otherwise a `default_T()` glue that fills each part (`T r = {0}; r.f0 = ...`). Nothing
changes for a program that doesn't call `default` or `take` on a new type: no glue, the same
C (checked for every run test, benchmark, example and eiderc itself).

**Oracle changes** (`BLESS=1`, reviewed): the IDE goldens' prelude symbol count (two more:
the trait and its method); compiler/tests/check/fail/e0115_take_no_empty.ei used a record of
an i32, which has a Default now, so it holds a Chan instead (same error, same position), and
its help is the new one.

**Tests.** Run: compiler/tests/run/defaults.ei (every built-in default, a derived record of
all of them, an own impl for an enum and for a record used inside a derived one, generic
`T.default()`, `take` in generic code with the bound, `take` of records, enums, integers and
tuples, the four of before; hand-checked .out, leak-free, sanitizers). Compile-fail
(compiler/tests/check/fail): `e0605_take_needs_default`, `e0605_default_needs_bound`,
`e0601_default_enum`, `e0601_default_part`, `e0601_default_bound_unmet`,
`e0601_default_drop_record`, `e0115_default_as_method`, `e0115_take_enum_no_default`,
`e0604_default_orphan`, `e0602_default_signature`, `e0409_default_generic_head`;
tests/checks/fail/e0605_take_type_param.

## C8.24: `Error`, `Failure` and context (std/error)

Roadmap P0.6, the language half after C8.21's `From` for `?`: an `Error` trait with a
message and a cause, error values that print their chain, and `.context(...)` that works
with `?` and `From`. Code: std/error.ei (new module); no compiler change.

```eider
import std.error

type ParseError = { line: u32, what: String }

impl error.Error for ParseError {
    fn message(self) -> String { self.what.copy() }
    fn source(self) -> Option[error.Failure] { None }
}

fn settings(text: String) -> Result[Config, error.Failure] {
    let port = parse_port(text)?                          // From: ParseError -> Failure
    let cfg = parse(text).context("parsing the config")?  // context around any Error
    Ok(cfg)
}
// an Err prints as `parsing the config: expected a number`
```

- **`trait Error { fn message(self) -> String  fn source(self) -> Option[Failure] }`**: what
  an error type implements to be reported and wrapped. `source` is the error under it, as a
  Failure: without dynamic types (P0.7) a cause can't be "any Error", so a chain is a chain
  of Failures, and `Failure.of(e)` turns any Error (with its sources) into one.
- **`type Failure = { message: String, cause: Option[Box[Failure]] }`**: an error as a chain
  of messages, outermost first. `Failure.new(msg)`, `f.wrap(msg)` (a new outer message),
  `f.chain()` (every message), `f.root()` (the innermost), `f.source()`; it implements
  Error itself, and Show prints `outer: inner: root`.
- **Context.** `r.context("...")` on a `Result[T, E]` with `E: Error` (E0601 "type bool
  doesn't implement trait `error.Error` (required by `Result.context`)" otherwise) is
  `Result[T, Failure]` with the message around the error; `r.with_context(|| ...)` makes
  the message only on an error (nothing runs on success); `o.context("...")` on an Option
  makes None a Failure. Wrapping a Failure in context keeps its chain (it is an Error).
- **`?` and From.** `impl[E: Error] From[E] for Failure`, so in a function returning
  `Result[T, Failure]` every `x?` on a `Result[_, E: Error]` converts (C8.21; a Failure
  passes unchanged). An application error converts from a Failure with its own
  `impl From[error.Failure] for AppError`, and then `?` goes on working across layers.

**Why std, not the prelude** (decision C127). (1) The prelude is compiled by the seed
whenever anything is built (scripts/ei builds the compiler with it), and the impls a
prelude Failure needs (its Show, its `From`) are impls of language traits for a prelude
type, which the orphan rule rejects in the prelude itself, so the prelude can't hold them
until a seed that exempts it; std/error compiles with the seed as it is (tests: it builds
with both). (2) Layering (LAYERS.md): the language part of P0.6, `?` converting through
`From`, is in the prelude (C8.21); how an error is reported (a chain of messages, the `: `
text) is library policy, which std owns and can change without a compiler release. (3) Zero
cost: a program that doesn't import std/error doesn't parse it, and one that does pays only
for what it calls (generic methods are instantiated on use; `with_context` builds nothing on
success).

Tests: compiler/tests/run/errors_context.ei (an Error impl with and without a source, `?`
through `From`, `.context` and `.with_context` on Results, `.context` on Options, the
chain, the root, a Failure into an application error by `From`, printing; hand-checked .out,
leak-free, sanitizers); compile-fail `e0601_context_needs_error`, `e0401_failure_no_from`.

**Remaining.** `dyn Error` causes (P0.7); `main` returning `Result[(), Failure]` printing
the chain (C8.2's list of printable `Err`s). (std's own errors implement `error.Error`
since C322: String, the errors of fs/io/proc, through an impl in std/error, and
stream.Error, strings.ParseError and encoding.DecodeError in their modules; docs/std.md
"Errors and std/error".)

## C8.25: method chains across lines

docs/services.md N13. Code: parse.ei (`at_chain_line`, `postfix`).

A line whose first token is `.` continues the expression of the line before it: the
newline (and any blank or comment-only lines between) is not a separator there.

```eider
let op = openapi.op("GET", "/users/:id")
    .summary("Get a user")
    .param(openapi.path("id", openapi.string()))
    // the success response
    .response(200, "the user", user_schema)
```

**The rule, precisely** (decision C128): in a postfix chain (after an operand, a call, an
index, a field or a method call), when the next token is a newline and the first token
after the run of newlines is `.`, the newlines are skipped and the chain goes on with that
`.`. Nothing else changes: a line ending with `.` is still an error (the field name must
follow on the same line), operators at the start of a line still start a new statement (since 0.10.7 some continue it:
"C8.130"), and `..` (a range) is another token. **No valid program changes
meaning**: no statement or expression can start with `.`, so before this a line starting
with `.` was always E0001 "expected an expression" (the seed reports exactly that for
compiler/tests/run/chains.ei).

**Syntax changes** (for the tree-sitter grammar): the newline is an extra (skipped) before
a `.` that continues a `field_expression`/`call_expression`, e.g. with an external scanner
that drops a newline whose next non-blank line starts with `.`.

Tests: compiler/tests/run/chains.ei (builder methods over several lines with a blank and a
comment line between, fields and tuple fields, a chain as a block's value and inside call
arguments, a line not starting with `.` ending the statement; hand-checked .out);
compiler/tests/parse_ok/chains.ei (the AST: one chain).

## C8.26: dotted imports

Issue #91 (decided with the user on 2026-10-31; C280-C287). Code: parse.ei ("dotted imports":
`dotted_import`, `qualified`), resolve.ei ("dotted imports": `locate_dotted`, `bind_alias`,
`import_fixes`, `migrate_imports`), ide.ei (`module_refs`, `use_tok`, `ns_at`), dump.ei.

Imports name modules by dotted paths instead of quoted file paths:

```eider
import core.sys
import std.{bytes, encoding, fs}   // a group
import std.encoding as enc         // an alias
import json                        // a dependency's entry module
import json.stream                 // a module inside a dependency
import std                         // the package namespace: std.bytes.split(...)
import pkg.manifest                // a module of your own package, by the package's name
```

**Syntax** (parse.ei). `import` followed by a string is the quoted form, as before.
Otherwise a module path: identifiers (not keywords) joined by `.`, then either `as name`,
or `.{ member, ... }` with each member a module path with its own optional `as` (newlines
and a trailing comma allowed inside the braces; a group is one IImport per member, at the
member's position), or nothing. The default alias is the last segment. `import std` and
`import core` (one segment, the toolchain packages) are namespaces. `*` where a segment or
the path should be (`import std.*`, `import * from std`) and `from` after a path (`import
bytes from std`) are E0001 with the help "name each module, or group them: `import
std.{bytes, fs}`; or import the package namespace, `import std`, and write
`std.bytes.eq(...)`". `from` stays an ordinary identifier (it is a method name: `From.from`).
An IImport's slot c is the form (IMPORT_QUOTED 0, IMPORT_DOTTED 1, IMPORT_NAMESPACE 2,
IMPORT_IMPLIED 3); a is the path with `/` between segments (`std/bytes`, the spelling of a
package import, so the resolver reuses `locate`); d/e where the path starts (for the quoted
form, the string token: the fix's position).

**Resolution, precisely** (resolve.ei `locate_dotted`), for `import s1.s2...sn` in module m:

1. `s1` is `std` or `core`: the toolchain's file `<root>/s1/s2/.../sn.ei`; one segment is
   the namespace.
2. m is in a package P (its eider.toml parses): `s1` must be P's own name or one of P's
   direct dependencies; then it is the package import `"s1/s2/.../sn"` of C8.3 (one
   segment: the entry module; through eider.lock for a dependency). `s1` both P's name and
   a dependency's is **E0812**. Anything else is E0809 "unknown module `a.b`: `a` is
   neither this package (`P`) nor one of its dependencies (<eider.toml>)"; when `a/b.ei`
   exists beside m or at P's top, the help is "this package's own modules are imported by
   its name: `import P.<path>`", else the `eider-pkg add` help.
3. m is in no package: the file `s1/s2/.../sn.ei` relative to m's directory (a sibling
   module by its name, `import util`; below it, `import lib.geo`). There is no way up
   (`"../lib/geo.ei"` stays quoted) and no package but std and core. The module's identity
   and name are those the path import of that file has (its stem), so nothing changes in C.

A missing file is **E0804** "unknown module `std.nope`" (help: there is no file <path>; in
no package, which file `import x.y` names). Module identity, names and C names are C8.3's:
the import form never enters them, so a program's C is byte-identical whichever form loads
its modules (test-compiler.sh "migration" holds the whole compiler to that).

**Aliases.** Two imports of one module with different aliases are fine, and so is one alias
for one module twice. A dotted import whose alias already names another module, or a
namespace (`import std` and `import foo.std`), is **E0813** at the second import ("the
alias `fs` already names another module (imported on line 3)"; help: `as`). The quoted form
keeps its old meaning (the later import wins), so no existing program breaks.

**Namespaces, loaded lazily.** `import std` binds `std` to no module (its Alias has prefix 0).
In an expression, type or pattern, `std . m . Name` (the parser's `qualified`, only when the
first identifier is a namespace alias of the file) is a qualified name whose qualifier is
the symbol `std.m` (a name no identifier can spell), and the first such use adds an implied
IImport of `std/m` with alias `std.m`, after the file's items; its Alias takes effect from
the namespace's import, its diagnostics are at the use. So a module behind a namespace is
loaded only when a use names it, and everything downstream (checking, `eiderc caps` and the
E0204 grants, `eiderc doc`'s links, ide.ei's refs, the modules a program loads) sees exactly
the modules used, through the ordinary import machinery. A namespace use names one module,
then an item: `std.encoding.base64` is not a module path in code (import it). Importing both
`std` and `std.bytes` is allowed: one module. Messages show the module's stem as before
(`strings.Builder`).

**The quoted form, deprecated silently.** It works as before and nothing reports it.
`import_fixes` computes, per quoted import, the dotted path that loads the same canonical
file (`dotted_of`: std/core, the importer's own package by its name, a declared
dependency by its name, or in no package the file below the importer's directory), checks
it through `locate_dotted`, and gives a machine-applicable fix (diag.Fix over the string
token; `as <old alias>` added when the default alias would change). `eiderc migrate-imports
<file>` prints the file with the fixes applied; `--json` prints them, one line each, in
diagnostics' fix format: `{"deprecated":"quoted-import","span":...,"message":"the quoted
import is deprecated: `import std.fs`","fix":{"at":...,"delete":N,"insert":"std.fs"}}`.
An import with no dotted form has no fix: a file outside the importer's package and its
dependencies, `..` from a file in no package, and a path segment that isn't an identifier or
is a keyword (compiler/comptime.ei).

**Migration** (`scripts/migrate-imports-dotted.sh [--keep-seed] <file or dir>...`, which runs
`eiderc migrate-imports` on every .ei with a quoted import and lists what stays quoted).
First with `--keep-seed` (#91): core, std, packages, tests and examples of eider-lang, every
sibling repository (eider-toml, eider-json, eider-markdown, eider-http, eider-rpc,
eider-openapi, eider-profiler, eider-analyzer), re-vendored (into what is now .vendor/, pinned by vendor.lock), the docs'
code blocks and tests/pkg/run.sh's generated programs, leaving quoted what the seed then built
the compiler from: compiler/, std/{bytes,fs,io,env,proc}.ei and core/{sys,version}.ei, with
scripts/eider-pkg and scripts/docs.sh building with compiler/ as the seed built it
(target/eiderc-next) while the seed had no `migrate-imports`. Then, after the seed that
knows dotted imports (#95): `sh scripts/migrate-imports-dotted.sh compiler std core`, the
compiler's tests with them; compiler/comptime.ei renamed consteval.ei (`comptime` is a
keyword, so no module path names it; it was only ever imported as `consteval`), now `import
eiderc.consteval`, which changed that module's C names once; the fallbacks in
scripts/eider-pkg and docs.sh's `migrate-imports` probe dropped (docs.sh still falls back to
target/eiderc-next when the seed's `eiderc doc` fails); the goldens that quote an import or
point at its span blessed (compiler/tests/parse_ok/*.ast, ide/*.ide, pkgs/app/grants_fs.out
and ide.out); the seed regenerated.

Kept on purpose, and listed in `scripts/check-imports.sh` (verify's "imports" leg, which fails
on any other quoted import in an .ei file or a page, and on a listed file that has none
left): the compiler's tests of the quoted form (compiler/tests: its parse, the diagnostics
reached through it, IDE spans, package imports the migration can't rewrite), tests/checks's
e0804_missing_module and e0809_not_a_dependency, errors.md's E0809 example, and
tests/crypto's imports from a file in no package upward (`"../../packages/crypto/crypto.ei"`).
The entry eiderc doc and migrate-var generate stays quoted (internal).

**When the quoted form becomes an error** (C361): it stays accepted with no warning through
0.1.x; from 0.2.0 eiderc warns on each quoted import, with the `migrate-imports` fix attached
(an analyzer quick fix); it is an error (E0001 with the fix) from 0.3.0, and the parser's
quoted path, `import_fixes` and E0809's quoted-only cases go then.

**Style** (docs/site/reference/modules.md): import the modules a file uses heavily directly
(`import std.{bytes, fs}`), and reach occasional ones through the namespace
(`std.time.mono_ms()`).

**Tests.** tests/checks: e0001_import_wildcard, e0001_import_from, e0804_unknown_module,
e0804_unknown_module_namespace (a use through the namespace), e0812_ambiguous_package (with
lib/selfdep, a package that depends on itself), e0813_alias_clash, and
pass/pass_dotted_imports (group across lines, alias, sibling module, namespace, a type and a
pattern through it). compiler/tests/pkgs/app: dotted (run: entry and inner modules of
dependencies, own module by name, vendored and stored git packages, namespace),
dotted_caps (`eiderc caps` reports only the std modules a namespace use loads),
dotted_own and dotted_unknown (E0809's two helps). compiler/tests/ide/dotted (refs from
import segments and aliases, group members, and the module segment of a namespace use;
compiler/tests is in package eiderc, so it imports `eiderc.tests.ide.lib.shapes`).
compiler/tests/doc/shapes/util/ns.ei (a signature through the namespace links to
std/time#Duration). compiler/tests/parse/import_no_path.ei is now `import 42` (`import
util` is valid). test-compiler.sh "migration": the dotted rewrite of the copy of core,
std, packages and compiler leaves only the comptime import quoted, and this compiler's C for
the migrated compiler equals its C for compiler/.

**Syntax changes** (for the grammar and the analyzer): tree-sitter-eider 0.1.1
(`import_declaration` with `path: (module_path (identifier)+)`, `alias:`, `group:
(import_group (import_member path: alias:)+)`; `scoped_type_identifier` with several
`path:` qualifiers for `std.bytes.Buf`); eider-analyzer 0.1.1 (the stand-in, completion of
module paths after `import` and in `{}`, hover and definition on path segments).

## C8.27: incremental builds

Issue #129 (U25, decided with the user on 2026-10-31; C380-C397). Code: build.ei (units, the
object and link caches, the job runner, eviction), llvm_units.ei (the LLVM module cut into
units), driver.ei (each backend's units, ThinLTO), main.ei (`-j`, `eiderc cache`), sha256.ei
(streaming, with bitwise operators). LLVM is the only backend from #125/#128 on (U23), so the
units are LLVM's; the C backend, until #128 removes it, builds as three units (its program's
C and the C core's two sources) through the same cache.

Before: the front end is whole-program and its output is one translation unit, compiled by
one `cc` and cached as one binary (`bin/<key>`, key over the whole generated text). Any
edit anywhere recompiles everything; building eiderc at -O2 is one 30 s gcc process on 4.7 MB
of C while 15 cores idle, and even a no-op rebuild hashed the 4.7 MB at 50 ns a byte (0.23 s
of its 0.52 s).

### Units

A **unit** is the smallest thing compiled and cached on its own: a text the backend produced,
the command that compiles it, and the extra key parts its object depends on (build.ei
`Unit`). The backend decides the boundaries; build.ei never looks inside a unit. The
boundaries are chosen so that a unit's text changes only when something its object really
depends on changes. For the LLVM backend (llvm_units.split; `run`, `test` and `build`):

| unit | contains | its text changes when |
|---|---|---|
| `mod.<n>` (one per module) | the functions whose body comes from module n (`Ir.fns[f].file`), its closures and the C-convention wrappers of its functions | that module's source changes, or the layout or signature of something it uses |
| `inst.<k>` (16 shards) | the monomorphized generic instances (an IR name with `[`), shard `hash(IR name) mod 16`, whatever module instantiated them | an instance of that shard is added, removed or changes |
| `glue` | the per-type glue, `main`, the test driver, the exports (llvm.GLUE, since #128) | the set of glue, tests or exports changes |
| `eider_rt`, `eider_core` | the C core | the core or the flags change (so: almost never) |

For eiderc that is 44 LLVM units (27 modules with functions, 16 shards, the glue) and the
core: 46 objects. Why shards for instances rather than "with the module that uses them": an
instance such as `List[String].push` is used by many modules; put with its user it would be
compiled once per user and invalidated by every edit to any user, and a unit of its own per
instance would be thousands of compiler processes. Hash shards keep each instance in exactly
one unit whatever uses it, so editing `diag.ei` recompiles `mod.<diag>` and nothing else,
unless the edit adds an instance (its shard changes) or changes a type's layout (the units
that use the type change, as they must). 16 shards (C383): eiderc has ~1,400 functions, and
16 keeps 16 cores busy on a cold build. Since #128 the per-type glue is IR, in one `glue`
unit (sharding it like the instances, by the type's stable name, is a later step).

The split works on the module's text (llvm.ei records which IR function each part of
`Out.ll` is, `Out.owner`; C392). Each unit is a complete module: `source_filename` (the unit's
name), the named types it uses closed over the types they mention, its functions, the private
constants it uses (copied into every unit that uses them: they are `private unnamed_addr`),
and a declaration of every function it calls that is defined elsewhere: from that
function's own `define` line (`declare hidden ...`) for another unit's, the module's
`declare` lines for the core's and the intrinsics. A constant can name others (a table of
names, the trap files): the unit gets them too. A function another unit calls
becomes `define hidden` (external in its object, invisible outside the program); the rest
stay `internal`, so -O2 still sees most functions as local. So that an edit stays local, a
unit's text holds nothing numbered program-wide: the types (`%t<type id>`, numbered by the
program's type table, which an edit anywhere can renumber) become `%T<k>` and the constants
(`@.s<string index>`, `@.m<n>`) `@.c<k>`, both numbered by first use in the unit (C393).
Function names are already stable (constraint 1 of "Compile speed"). What remains numbered:
trap lines encode `file index * 2^20 + line` with the module's position in the program
("C8.16"), so an edit that adds or removes a module renumbers the units of the modules after
it (C394; a per-module file symbol would fix it, with #128's trap table).

The units are the whole module's text rearranged, every function unchanged but for those
names and its linkage, so the program is the same: the 407 runs of scripts/llvm-diff.sh
(-O0, -O2 with ThinLTO, allocation counts, ASan+UBSan) are byte-identical to the C backend
through units, and the eiderc built from units emits byte-identical C and LLVM IR for
compiler/main.ei. Not split: `-g` (one DWARF compile unit; splitting the metadata is later),
`build --lib`, and `EIDER_LLVM_UNITS=0` (the whole module as one unit, for comparison).

An object must not depend on where it was compiled, or ThinLTO's output (which reads every
module's identifier) would differ between two caches: build.compile writes each generated
text to a directory of its own (`u<n>/<name><ext>`) and compiles it from there by relative
names (C395). `-j 1` and `-j 8`, and two caches, give byte-identical programs (tested).

### The cache key and layout

Keys are SHA-256 (sha256.ei) over length-prefixed parts (`build.key`: `<len>:<bytes>` for each
part, streamed, so a key over large parts concatenates nothing). sha256.ei now uses the
bitwise operators (C8.2, which the seed has): 4.7 ms per MB instead of 52 ms (C381).

```
<cache>/                     $EIDER_CACHE, else $XDG_CACHE_HOME/eider, else ~/.cache/eider
  obj/<k2>/<key>.o           a unit's object
  bin/<k2>/<key>             a linked program
  man/<k2>/<key>             a program manifest ("C8.118: the program manifest")
  lto/                       lld's ThinLTO cache (release builds; lld prunes it)
  tmp/eiderc-<ms>-<n>/       one work directory per process
  trimmed                    stamp: when the size limit was last applied
```

`<k2>` is the key's first two hex digits, so no directory grows past a few hundred entries
(fs.list sorts its listing). The unit key covers, in order: the format tag `eiderc unit 2`,
the compiler's identity (`build.tool_id`: `<cc> --version` and `LIBRARY_PATH`, `CPATH`,
`C_INCLUDE_PATH`), the whole compile command (compiler, every flag, `EIDER_CFLAGS`, `-I`
path, target and `-O` level), the unit's extra parts (the bytes of the headers it includes:
`eider_rt.h`, `eider_core_ext.h`, `eider_prof.c` when profiling), its extension and its text.
The text already holds everything else the object depends on (the target triple and data
layout in LLVM IR; file names for traps), so the eiderc version is not a part: two eiderc
versions that emit the same text share the object. The link key covers `eiderc link 3`, the
linker's identity, the link command, every object's key in link order, the arguments after
the objects (`-l` libraries), and the contents of the libraries the command names (#265,
build.ei `lib_ids`): for each `-l<name>` the first `lib<name>.so` or `lib<name>.a` along the
command's `-L` directories, and each `.a`, `.o` or `.so` given by path, as path and SHA-256.
So a C library that is rebuilt links the program again. Not in any key, as before: the contents
of libraries the linker finds in its own directories (system libraries, known by name) and of
system headers beyond what `--version` identifies.

A hit costs a stat and a `fd.touch` (the entry's time is its last use, for eviction); a
no-op rebuild of eiderc (three units with the C backend) hashes 4.7 MB in ~25 ms and links
nothing.

### Parallel compilation

`build.compile` computes every unit's key, takes the hits, writes the misses' texts to the
work directory and gives their commands to `build.run_jobs`, which keeps at most `-j N`
running (child processes through std/child: start, `try_wait` with a back-off of 1 to 8 ms,
`wait` for the last one; the compiler has no threads, "Writing the compiler in today's
Eider"). The default is `$EIDER_JOBS`, else the CPUs this process may run on: Linux's
`Cpus_allowed_list` (so `taskset` counts), capped by a cgroup v2 quota (`cpu.max`, so a
container's limit counts), else the online CPUs, else 1 (`build.cpus`). Each object is renamed
into the cache as soon as all compiles succeeded; the first failing unit (in unit order, not
completion order, so the message doesn't depend on timing) is reported, its source kept in the
work directory. Compilers' output goes to eiderc's stdout and stderr (interleaved when
several fail), or to /dev/null for comptime evaluators. `-j 1` and `-j 8` make byte-identical
objects and programs (tested).

### Linking

`build.link` links the objects (in unit order) with the compile command's compiler and flags
and then the `-l` libraries; with the cache on, the program is a cache entry (`bin/`), keyed
as above, so a no-op rebuild runs no compiler and no linker. `build` copies it out, `run`
executes it in place, as before. Debug builds link with `$CC`'s default linker: linking
eiderc's 48 objects is ~0.1 s of its 0.9 s edit (lld would save part of that; later). A library (`build --lib`) archives the same objects (`ar`) and links them
`-shared`; it is not cached as a whole (it is written next to `-o`).

### Release builds: ThinLTO and lld's cache

Before #129 a release LLVM build was full LTO over one module (`-flto`, with lld or gold):
single-threaded, ~30 s for eiderc, and every edit redid all of it. Now (C396) a release build
compiles each LLVM unit with `-flto=thin` (the unit object is bitcode with a
summary, still cached by its text) and links with

```
clang <cc flags> -flto=thin -fuse-ld=lld \
  -Wl,--thinlto-jobs=<-j> \
  -Wl,--thinlto-cache-dir=<cache>/lto \
  -Wl,--thinlto-cache-policy=prune_interval=15m:prune_after=168h:cache_size_bytes=<limit/4>
```

ThinLTO optimizes every module in parallel, importing across modules what the summaries say
is worth inlining (the glue into the modules' functions); lld's cache keys each
module's optimized object by the module's hash and everything imported into it, so after an
edit only the edited module and the modules that import from it are optimized again; the rest
come from `lto/`. The job count and the cache flags are not part of the link key (build.link
`nokey`): they don't change the program. lld prunes `lto/` itself under the policy above;
`eiderc cache trim` counts its size but leaves it to lld, `clean` removes it. Without lld
(probed with a one-line `-flto=thin -fuse-ld=lld` link; gold is no longer used), with
`EIDER_LLVM_LTO=0` or when EIDER_CFLAGS ends with -O0, a release build links native -O2
objects. The C core stays native objects.

### Eviction and size limits

`EIDER_CACHE_MAX` (bytes, or with `K`, `M`, `G`, powers of 1024; default 5 GiB, `0`: no limit)
bounds the cache. After a build that added entries, `build.maybe_trim` applies it when the
stamp `<cache>/trimmed` is missing or older than 15 minutes (it touches the stamp first, so
concurrent builds don't all walk the cache): the least recently used objects and programs
(oldest `mtime`; every hit touches its entry) are removed until the cache is under 90% of the
limit, so the next builds don't trim again at once. Work directories older than a day (left by
a process that was killed) go too, and entries of the layout before C8.27 (`core/<key>/`)
always. `eiderc cache size` prints each kind's files and bytes, the total and the limit;
`eiderc cache trim` applies the limit now; `eiderc cache clean` removes every entry (work
directories of running builds stay). A cold -O2 build of eiderc adds ~2.5 MB of objects and
~2 MB of program with the C backend, so 5 GiB holds well over a thousand builds' distinct
entries (phase 2 measures the LLVM units' sizes).

### Concurrency

Every entry is made in the process's own work directory (an exclusive mkdir) and renamed into
place, as the driver already did: a concurrent eiderc sees no entry or a complete one, two
processes making the same entry both succeed and the last rename wins (the files are
identical, the key being their content). Eviction can't make that safe by renaming alone,
because it removes what another build may be about to link: so `trim` never removes an entry
used in the last 10 minutes (`GRACE_MS`; a hit touches the entry before the link reads it),
re-stats each candidate just before removing it, and a link that fails while one of its
objects has vanished (a `cache clean` at the wrong moment) compiles the missing units again and
links once more (`driver.build_units`). Tested: twelve concurrent runs of one program on an
empty cache, eight parallel builds of four programs into one cache (one object per program
plus the core's two, no work directory left), and the LRU and automatic trims.

### The front-end cache

The front end is whole-program (resolve, check and lower see every module). The issue asks
for a per-module cache of parse and resolve results keyed by file hash first. Measured with
`scripts/frontend-bench.sh` (compiler/tests/bench/frontend.ei; 2026-10-31, 16 cores, medians
of 5 runs, -O2 eiderc), against the lower bound of reading a parse back: every module's AST
nodes, extra words and tokens as little-endian u32s, read and decoded into the same Lists, with
no symbol remapping, kinds or strings (so a real cache can only be slower):

| program | modules | source | load (lex, parse, resolve) | lex+parse alone | SHA-256 of the sources | consteval+check | cached parse: bytes | read+decode |
|---|---|---|---|---|---|---|---|---|
| compiler/main.ei | 38 | 1.05 MB | 66 ms | 49 ms | 3.5 ms | 85 ms | 19.3 MB | 109 ms |
| every std module (compiler/tests/bench/allstd.ei) | 35 | 0.25 MB | 16 ms | 8 ms | 0.8 ms | 12 ms | 3.8 MB | 20 ms |

The lexer and parser run at ~45 ns a byte; a parse is ~18 bytes per source byte (an AST node
is 15 words, a token 8), and decoding it in Eider costs more than making it. A parse cache
would be 2.2-2.4 times slower than parsing again, before symbol remapping (the interner is
program-wide, so a cached module's symbol ids would have to be renumbered by node kind),
which is also where it would be fragile. Not built (C389); file hashing (3.5 ms per MB) is
cheap and is what the next step uses.

What would pay instead, kept for later (item 1 is built: "C8.118: the program manifest", which
is where its format and rules are; the text below is the plan as it was):

1. **A whole-program manifest** (the no-op build). Key: the command, its flags, the entry's
   canonical path, the eiderc binary's identity and the variables resolve reads (`EIDER_ROOT`,
   `EIDER_HOME`). Value: every file resolve read (path, SHA-256: modules, the prelude,
   eider.toml, eider.lock) and every path it probed and found missing (a new `eider.toml` above
   a module, a module that would now shadow another), plus the backend's unit keys and the
   link key. On a hit with every file unchanged and every probe still missing, the build is the
   link-cache entry: no front end at all (today a no-op build of eiderc is ~0.25 s of front end
   and lowering, 0.03 s of hashing). The hard part is recording the probes: resolve's file
   access would go through `resolve.Files` everywhere (it does for module texts already) so
   the manifest sees every probe.
2. **Per-module lowering by interface hashes** (the clean interface-hash design the issue
   asks about). A module's *interface* is what other modules can see of it: its public types
   with their layouts, function signatures (with capabilities), traits and impls, constant
   values (comptime included) and its public generic templates' source. Its interface hash is
   the hash of that, plus the interface hashes of the modules its interface mentions. Checking
   stays whole-program (instances and coherence are global, and the diagnostics' order is the
   whole program's), but the backend text of `mod.<m>` is a function of m's typed IR, which is
   a function of m's source and its imports' interfaces: key `mod.<m>`'s *text* by (m's
   source hash, its imports' interface hashes, the eiderc identity) and skip lowering it
   when the key is known (the unit key then follows from the cached text). That saves lowering
   and LLVM emission for unchanged modules (two thirds of a no-op front end) and keeps check
   as it is. It needs the type ids in the IR to stop being program-wide (a unit's text names
   types by stable name already; the IR would need to as well, or lowering to be per module
   from stable keys). For checking itself the same interface hashes would allow caching a
   module's typed IR, but the decode cost measured above makes that unattractive until the IR
   has a compact form.

### Measurements

Phase 1 (the C backend; 2026-10-31, 16 cores, gcc, wall clock). `scripts/build-bench.sh
<eiderc>...` builds compiler/main.ei from a copy of the tree on an empty cache per row: cold,
no-op (median of 3), then an edit to a message in compiler/diag.ei, then one in std/proc.ei;
`release` is `build` (-O2), `debug` is `run -- --version` (-O0). `main` is main's compiler,
`#129` this one, both built at -O2 by the seed's eiderc. Seconds, one run each (a shared
machine: differences under ~10% are noise):

| compiler | build | cold | no-op | edit compiler/diag.ei | edit std/proc.ei |
|---|---|---|---|---|---|
| main | release | 35.33 | 0.57 | 37.87 | 34.23 |
| main | debug | 8.00 | 0.57 | 7.75 | 7.52 |
| #129 | release | 34.67 | 0.31 | 32.19 | 31.60 |
| #129 | debug | 6.94 | 0.28 | 6.80 | 6.84 |

Small programs (`eiderc run tests/run/adt.ei`, median of 5): cold 0.30 s before, 0.18 s now
(the core's two sources and the program compile in parallel); no-op 0.021 s, 0.008 s. SHA-256
(sha256.ei) of 1 MB: 52 ms before, 4.7 ms now.

Cold builds and edits of eiderc barely change: its C is one 4.7 MB unit, so any edit
recompiles all of it and gcc on it is the whole time. No-op builds halve: they are now the
front end and lowering (0.25 s) plus hashing (0.03 s). Edits become cheap in phase 2, when an
edit changes one unit of many.

Phase 2 (2026-10-31, 16 cores, gcc and clang 22, wall clock, one session; measured just
before #128 made LLVM the default backend, when `--backend=llvm` still selected it):
`scripts/build-bench.sh` on eiderc for five configurations; after each time, in parentheses,
the unit objects that step compiled (main's compiler has the old cache layout: not counted).
`main-c`: main's compiler, C backend, the whole-program binary cache (one cc per build, binary
keyed by the whole C). `main-llvm`: main's `--backend=llvm` (one module, full LTO, no binary
cache). `c`: this compiler, C backend. `llvm-whole`: this compiler, `--backend=llvm` with
`EIDER_LLVM_UNITS=0` (one LLVM unit through the new cache, ThinLTO). `llvm-units`: this
compiler, `--backend=llvm`, the default. Release is `build` (-O2), debug `run -- --version`
(-O0):

| configuration | build | cold | no-op | edit compiler/diag.ei | edit std/proc.ei |
|---|---|---|---|---|---|
| main-c | release | 42.57 | 0.69 | 42.11 | 42.31 |
| main-c | debug | 9.42 | 0.69 | 9.23 | 9.11 |
| main-llvm | release | 30.82 | 30.73 | 30.94 | 30.31 |
| main-llvm | debug | 2.27 | 2.05 | 2.03 | 2.04 |
| c | release | 41.51 (3) | 0.36 | 42.80 (1) | 38.81 (1) |
| c | debug | 8.43 (3) | 0.36 | 8.86 (1) | 8.91 (1) |
| llvm-whole | release | 33.83 (4) | 0.69 | 30.84 (1) | 29.86 (1) |
| llvm-whole | debug | 1.69 (4) | 0.58 | 1.66 (1) | 1.69 (1) |
| llvm-units | release | 12.77 (48) | 0.88 | 8.53 (1) | 1.75 (1) |
| llvm-units | debug | 1.88 (48) | 0.80 | 0.88 (1) | 0.89 (1) |

Against the whole-program cache (main-c): a release build of eiderc after an edit goes from 42 s
to 1.8-8.5 s, a debug one from 9 s to 0.9 s; a cold release build from 43 s to 13 s. Against
the LLVM build without units (main-llvm, and llvm-whole through the new cache), the units make
the release build parallel (31-34 s to 13 s cold) and the edits cheap: one unit compiles, and
ThinLTO re-optimizes only what imports from it. An edit to diag.ei costs 8.5 s in release
because diag is imported by nearly every module (its functions are inlined into them, so lld
optimizes those again); proc.ei, used by the driver alone, 1.75 s. The debug edit is 0.9 s:
the front end and emission (0.5 s), the split (~0.1 s), one clang -O0 and the link. A no-op is
0.8-0.9 s against 0.6-0.7 s for one unit: the split and hashing 10 MB of IR; it is the front
end that remains, and the front-end manifest above is what would remove it.

After #128 (LLVM the default backend, with main's whole-IR binary cache, C440), the same
benchmark on the same day: `main` is main's compiler (one LLVM module, full LTO, the program
cached by the whole IR), `whole` this compiler with `EIDER_LLVM_UNITS=0`, `units` this
compiler's default:

| configuration | build | cold | no-op | edit compiler/diag.ei | edit std/proc.ei |
|---|---|---|---|---|---|
| main | release | 28.83 | 0.93 | 28.78 | 29.09 |
| main | debug | 2.57 | 0.93 | 2.32 | 2.33 |
| whole | release | 27.90 (4) | 0.62 | 28.44 (1) | 27.77 (1) |
| whole | debug | 1.66 (4) | 0.55 | 1.62 (1) | 1.63 (1) |
| units | release | 10.71 (48) | 0.81 | 7.31 (1) | 1.55 (1) |
| units | debug | 1.66 (48) | 0.73 | 1.00 (1) | 0.84 (1) |

So against today's whole-program cache: a release build after an edit 29 s to 1.6-7.3 s, a
debug one 2.3 s to 0.8-1.0 s, a cold release build 29 s to 11 s; a no-op 0.93 s to 0.73-0.81 s
(main hashes the whole IR with the old SHA-256).

The unit objects of a debug and a release build of eiderc take 8 MB, lld's ThinLTO cache 4 MB
and each linked program 2.4 MB, so the 5 GiB default holds hundreds of builds.

## C8.28: string literals

#17 and #13 (decisions U29, C461, C462, C466). Code: lex.ei (`raw_at`, `raw`, `literal`,
`finish`, `pieces`, `hole`, `multiline`), parse.ei (`interp_string`, `fmt_spec`), check.ei (`fmt_string`,
`fmt_hole`), llvm.ei (`fmt_builtin`), the runtime's `ei_str_pad` and `ei_str_fmt_i64/u64`
(core/eider_rt.c and core/wasm/eider_rt.c).

- **Interpolation.** Every plain literal interpolates. One with no `{expr}` is one Str
  token and a `str`, as before; `"a {x} b {n:>4}"` is a fresh `String`. The lexer turns it into
  FStart, an FText per text run (escapes decoded, `{{` and `}}` as braces), and for each hole an
  FHole, the expression's own tokens (lexed by the same scanner, bounded to the hole) and an
  FClose carrying the spec text, then FEnd. A hole ends at the first `}` or `:` outside
  `()`/`[]`; it can't contain `{`, `"` or a comment, so the lexer finds its end without
  parsing. The parser makes an EFmt of EStr and EHole parts and parses the spec into the
  EHole's slots (ast.ei). The checker evaluates the parts left to right into one String
  temporary (registered for its drop first, so a `?` in a hole frees it): text is
  B_STR_PUSH, a plain hole B_SHOW (the value's Show, as `print`), a width alone on a
  non-integer B_SHOW then B_STR_PAD (pads what follows the length taken before), and an
  integer with a spec B_FMT_INT. The spec reaches the runtime as one u64 (layout in
  `fmt_hole`). A type without Show is E0401 as for `print`; `+ # 0 x X b o` on a
  non-integer is E0412.
- **Raw strings.** `r"..."`, `r#"..."#`, `r"""`: a Str token of the bytes as written; they
  never interpolate.
- **Multi-line strings.** `"""` followed only by spaces before the line break; the closing
  line is the first whose text starts with `"""`, and its indentation is removed from each
  line (Swift's rule). A blank line may be indented less; any other such line is E0001.
  `\` at the end of a line joins the next. The token is one Str (FStart... with a `{expr}`)
  that spans lines: its `end_col` is a column of the closing line (tokens kept one line
  before this; nothing needs the end line).
- **Migration.** `{` in a plain literal meant itself before, so this changed the meaning of
  valid programs: `eiderc migrate-strings <file> [--json] [--portable]` (migrate.ei) and
  scripts/migrate-strings.sh rewrite each such literal (decision C466). `r"`, `r#` and
  `"""`+newline were all errors, and `"""x"""` on one line still lexes as three joined
  literals.
- **Bootstrap.** compiler/, core/ and std/ are compiled by the seed, so at the change their
  literals had to mean the same under both rules (seed/README.md): `--portable` made them raw
  strings or `\x7b`/`\x7d`, the feature landed with a seed that has it, and everything else
  was migrated after.

Tests: compiler/tests/run/interp.ei (every spec, Show of records and enums, a hole with
`?`, a closure, raw and multi-line strings; hand-checked .out), compiler/tests/lex_ok/
strings.ei (the tokens), compiler/tests/parse_ok/interp.ei (the AST), the lexer and parser
errors in compiler/tests/lex and compiler/tests/parse, tests/checks/fail/
e0412_spec_not_integer.ei, compiler/tests/check/fail/e0401_interp_no_show.ei,
compiler/tests/migrate/strings.ei (migrate-strings).

## C8.29: defer and errdefer

#15 (decisions C463-C465). Code: parse.ei (`at_defer`, `defer_stmt`), check.ei ("Defer":
`defer_stmt`, `run_defer`, `unwind`, `return_fails`, `leaves`).

`defer s` is an SDefer in the tree. The checker checks s where it is written, into IR it
throws away (this check reports errors and capabilities), and pushes an entry on the
innermost frame (an Owned with `l` = DEFER, its index in `C.defers`). Frames are where drops
are emitted, at the end of a block (pop_frame) and on each exit (unwind: `return`, `?`,
`break`, `continue`), innermost first, so a deferred statement runs in reverse order with
the drops and before the values declared ahead of it are dropped. Each time, s is checked
and emitted again in a frame of its own, with the scopes it saw (a copy kept with the entry:
its block's scope may already be closed) and with recording muted (no duplicate
diagnostics or IDE references). An `errdefer` is skipped on a normal exit, emitted on `?`'s
failure path, and on a `return` (or a function's last value) guarded by a tag test of the
returned value (`return_fails`: Err for a Result, None for an Option); with no `errdefer`
waiting, a return emits exactly what it did before. `leaves` walks s for a `return`, `?`, or
a `break`/`continue` of a loop outside s (E0309; closures and nested defers are their own).
An `errdefer` needs a function returning a Result or an Option (E0310, the fix deletes
`err`). A trap runs no deferred code (there is no unwinding).

`defer` and `errdefer` are words only at the start of a statement before a name or `{`
(`at_defer`), so programs using them as names keep their meaning.

Tests: compiler/tests/run/defer.ei (order, the value computed first, every exit kind,
labeled loops, errdefer on `?`, `return Err`, a last `Err` value and `None`, a deferred String
use before its drop, a closure, the words as names; hand-checked .out, no leaks),
compiler/tests/parse_ok/defer.ei, tests/checks/fail/e0309_return_in_defer.ei and
e0310_errdefer_without_result.ei, compiler/tests/check/fail/e0309_* and
e0201_defer_capability.ei.
## C8.11: the comptime interpreter

Wave 5 (#7; decisions C500-C503). Code: compiler/interp.ei (the interpreter),
compiler/consteval.ei (`eval_all`, `eval_one`, `mentions`/`gone`, `run_evaluator`); tests:
compiler/tests/run/comptime_interp.ei, the `*comptime*` cases of compiler/tests/check and
tests/checks, compiler/tests/run/comptime.ei and tests/run/comptime.ei.

**What runs.** Each comptime constant's evaluator program is checked as in "C7: comptime";
then, instead of lowering it to LLVM IR, building it with clang and running it,
`run_evaluator` hands the checked IR (`check.C`'s `ir`, `t`, `names`, as a `lower.P`) and the
IR function of `__ct` to `interp.run`, which returns the value (`interp.Val`) or the line
the built program would have written to stderr. The value is spliced in as before (an
integer as `EInt`, negative as `-(magnitude)`; a bool as `EBool`; a str as `EStr`, a new
string of the module). Nothing is written, no process starts, and no C compiler or
toolchain directory is needed: `eiderc check` and the IDE analysis (`ide.ei` no longer
reports a `toolchain` diagnostic for a program with comptime constants) work without one.

**The interpreter.** A value is `Val { k, n, b, xs }` (an integer as 64-bit two's complement
with signed kinds sign-extended, bool, text bytes, the parts of a record, tuple, array or
Box, a variant and its payload, List elements, a Map, a fn value with its captures, a cell
handle). Its Lists are copy-on-write, so a copy is a share: S_READ, S_CLONE and S_MOVE copy,
S_DROP only checks its place's bounds. A frame holds the function's locals, unassigned ones
reading as their type's zero (the backend's zeroed allocas). A place is resolved to its
root local and child indexes, bounds checked like `paddr`/`checks`; a write takes the value
out of its owner, changes it and puts it back, so a List with one owner is never copied by
a push. Calls pass `inout` arguments by copy-in, copy-out (exclusivity, E0301, makes that
the same as passing the place). Ref, Mutex and Chan are cells of the interpreter's heap.
Everything follows llvm.ei's lowering and glue, so results and trap messages are the built
program's:

- integer `+ - *` checked in 128 bits (fold.ei's `Wide`), `/ %` checking zero and MIN / -1,
  wrapping `+% -% *%`, shifts checking the count unsigned at the type's width, `as` checking
  the target's range, each with the backend's message and the statement's line;
- `==`, `<`, `compare`, `hash`, Show (`print`, `to_string`, `show`), `.copy()` and `Default`
  derived per type exactly as `g_eq`, `g_cmp`, `g_hash` (FNV-1a and `ei_hash_u64` for text,
  the same mixing per part), `g_show` (quoting), `g_copy` and `default_to` do, calling a
  type's own impl (Ir.impls) where the glue would;
- a Map keeps the runtime's table: slots by hash and linear probing, at 3/4 full a new
  table, of the same size when at most half of the slots are live (#298), else of
  `ei_grow_cap`'s capacity, removed slots, an existing key keeping its slot; so `for (k, v)
  in m`, `keys()`, Show and `==` see the slot order the built program sees;
- Ref accesses keep the run-time state (reads nest, an update excludes) with the runtime's
  messages; Mutex `get`/`set`/`update` and Chan `send`/`recv`/`close` work on one thread (a
  `recv` that would block forever stops the evaluation);
- core/sys.ei's `ec_str_len`, `ec_str_byte`, `ec_in_*` and `ec_out_*` are emulated (so
  `sys.lit` and `sys.to_string` work; the bulk `ec_in_set`, `ec_in_append` and `ec_out_copy`
  since 0.10.3), and every other extern is refused.

Refused, as E0807 "comptime evaluation of `X` failed: comptime evaluation can't ...": a
value of a record with its own Drop (C503; the built program would run `drop` when the last
share goes, which the interpreter doesn't track), threads, the clock, other externs, and
more than 10^9 IR statements. Calls nest at most 1,000 deep (`MAX_DEPTH`): deeper is the
runtime's own stack overflow message, `eider: runtime error: stack overflow (program:0)`.
The bound comes from the interpreter's own stack: each interpreted call costs about 4 KB of
the compiler's 8 MiB stack (measured with `-fstack-usage`), which is why `stmt` keeps only
the control flow and the builtins are split into groups (`value_op`, `text_op`, `list_op`,
`list_edit`, `map_op`, `trait_op`, `cell_op`, `ref_op`): a call made from a builtin (a closure, a user
impl) then adds a small frame.

**0.10.3: failed constants and the builtins that were missing.** Two bugs of the interpreter.

- *A constant that read a failed one.* A comptime constant whose evaluation failed stays in the
  later evaluators as a constant of the error type (`e` = 2), which checks silently. The
  checker's stand-in for a value of that type is an integer operand 0 (`poison_v`), so the IR of
  an evaluator that named a failed constant was not well typed, and the interpreter ran it: a
  failed integer read as 0 (and `10 / A` reported a second E0807), a failed record passed to a
  function was an integer where `at` expected parts, and the compiler trapped (`index out of
  bounds (compiler/interp.ei:415)`). Now `call` does not run a function that has a local of the
  error type (`runnable`, which also holds the refusal of float locals and is judged once per
  function and evaluation), and `op` (which returns a `Result` for this) does not read an operand of it:
  either stops the evaluation with `interp.POISONED`, and `eval_all` then fails the constant
  like the one it read, with no diagnostic (`quiet`, the code `cascade` as in check.ei). The
  same holds for a constant that uses a generated module that failed. Nothing in a program
  without a failed constant has the error type, so nothing else changes.
- *Builtins.* `value_op` and its siblings answered "can't run this builtin" for the in-place
  List operations, `slice`, `List.filled`, `Map.deterministic()`, `skip` outside a test and
  `Task.catch`, and `extern_call` did not know `ec_in_set`, `ec_in_append` and `ec_out_copy`,
  which core/sys.ei has used since "C8.50" (so `sys.to_string` had stopped working at compile
  time). All but `Task.catch` now run (`list_edit`; `shash` and `key_hash` for the Map; an
  extern's `inout` argument is copied out like any call's), and the message that is left
  names the builtin and the call's file and line (`no_builtin`). The table of every builtin,
  with the reason for each one that is not run, is in docs/site/reference/comptime.md, "What
  runs". A float literal used without a float local (`comptime 1.5 < 2.5`, `comptime "{1.5}"`)
  was read as local 0 of the frame and gave a wrong value; it is refused like every float.
- Tests: tests/run/comptime_builtins.ei (each new builtin through a few thousand pseudo-random
  operations, at compile time and at run time, compared), tests/safety/diff/gen2.ei (the
  generator now writes the List operations), tests/checks/fail/e0807_comptime_list_*.ei,
  `e0807_comptime_skip.ei`, `e0807_comptime_task_catch.ei`, `e0807_comptime_float_{literal,format}.ei`,
  `e0807_comptime_failed_{record,shapes,import,module}.ei`, tests/checks/pass/pass_comptime_list_ops.ei.

**Order and what an evaluator leaves out (C501).** `eval_all` tries the constants in item
order. An evaluator leaves out the pending constants (as in C7) and now also every function,
impl and plain constant that names one of them, and then whatever names those, to a fixed
point (`mentions` records what each item names and defines, a method by its name; `gone`
closes over it; a local named like an item counts too, which only defers). A constant whose
evaluator has a check error while other constants are pending is retried after them; a
round that makes no progress evaluates the rest in item order with only the pending
constants left out, which is C7's evaluator and so reports C7's errors. A check error that
is reported is the one of that evaluator too (an evaluator is rebuilt without the extra
items left out first). The diagnostics are sorted into item order. Consequences: a comptime
constant may use one declared later; a plain constant, and any function, may name a comptime
constant; an E0110 for a constant that is still pending (a cycle, or a constant naming
itself) gets the help "it is a comptime constant whose value depends on this one (a cycle of
comptime constants)". Any error in the rest of the program is still found by the first
evaluator, an E0201 there still loses its fix, and in the common case (no constant uses a
later one) each constant still costs one check.

**Types (C502).** `str` joins the integers and bool as a comptime constant type, judged by
spelling as before; the message for the others is now "`comptime` constants must be
integers, bool or str". Aggregates (records, tuples, arrays) stay out: plain constants can't
hold them (E0504).

**Cost.** `eiderc check tests/run/comptime.ei` (4 constants): 561 ms before, 9 ms after;
compiler/tests/run/comptime.ei (35 constants): 3,784 ms before, 36 ms after (medians of 7
runs, `EIDER_CACHE=off`, on an otherwise idle machine; most of the old time was clang and the
link per constant). `scripts/bench.sh` is unchanged (it has no comptime constants):
list_copies 3/3 ms, state 3/3 ms, str_append 5/5 ms, self (emit-llvm of compiler/main.ei)
420/409 ms.

**Tests.** compiler/tests/run/comptime_interp.ei computes ten cases twice, once as comptime
constants and once at run time, and prints whether they agree: Map slot order after inserts,
removals and growth (integer, text and own-Eq/Hash keys), derived and own Show with quoting,
hashes, wrapping and checked arithmetic, shifts, casts, comparisons and own Ord, closures and
List combinators, Ref/Mutex/Chan and `inout`, text bytes and UTF-8 checks, labeled loops and
`while let`, `Default`, `replace` and `take`. The C7 cases are unchanged except: E0110 for a
forward reference, a function naming a later constant, an imported module's forward
reference and late constant, and a plain constant naming a comptime one now pass
(compiler/tests/check/pass/comptime_{forward,later_in_fn,mod_forward,mod_late,plain_const}.ei),
an imported str constant passes (comptime_mod_str.ei), the E0807 message names str, and new
cases cover a cycle and a self-reference (E0110 with the help), Drop and runaway recursion
(E0807).

## C8.30: patterns

#98 and #105 (decisions C467-C469). Code: parse.ei (`arm`'s guard, `range_pat`, `record_pat`),
pats.ei (C_RANGE, `useful_int`, `missing_int`), check.ei ("Patterns": `const_pat`, `range_pat`,
`record_pat`, `same_binds`, `or_cond`, `guard_cond`; `compile_match`, `match_arms`, `bind_arm`).

- **Constants.** A name in a pattern that is a constant (`mget(c.consts, k)`, after unit
  variants) compares against it, lowered like its literal; a value not known as a literal (a
  computed bool) is a T_EQV test and sets `Lowered.opaque`: the row stays out of the matrix
  (in `let` and `for` it is refutable).
- **Guards.** Arm e = guard+1. `guard_cond` binds, checks the guard, stores it in a bool, and
  the arm's body binds again; a guarded row stays out of the matrix but is judged for
  reachability against the rows before it.
- **Or-patterns that bind.** `same_binds` holds every alternative to the first; `or_cond`
  copies the matching alternative's parts into `Arms.pre`, locals the arm's frame owns (a failed
  guard drops them).
- **Field patterns.** PRecord of PField; `record_rest` checks the names, `field_pat` gives each
  field its pattern or a wildcard, in declaration order, so the matrix sees the plain constructor.
- **Ranges.** T_GE and T_LE tests, and pats.C_RANGE with bounds biased so unsigned order is the
  type's. A column with a range is split at its patterns' bounds, one interval at a time; a
  column without one goes through the old code, keeping its witnesses.
- **String against `str`.** T_STRS, B_STR_IS: no allocation; C_STR for the matrix.

Tests: compiler/tests/run/patterns.ei (hand-checked .out, no leaks), compiler/tests/parse_ok/
patterns.ei, tests/checks/fail/e0117_*, e0118_*, compiler/tests/check/fail/e0101_range_gap.ei,
e0101_guard_not_exhaustive.ei, e0102_after_constant.ei, e0410_record_missing_field.ei,
e0113_record_field.ei; compiler/tests/check/fail/e0001_or_pattern_binds.ei became
e0117_or_pattern_binds.ei (a reviewed oracle change).

## C8.31: default methods

#45 and #75 (decision C470). Code: check.ei (`register_impl`, `register_defaults`, FnDef's
`imd` and `dflt`, `call_decl`).

A trait method with a body that an impl doesn't define is recorded (`Dflt`) and registered after
every impl as a method of the impl's type: an FnDef whose `md` and `node` are the trait's module
and method (so the body's names are the trait's) and whose `inode`/`imd` are the impl and its
module (for matching the receiver against the impl's target), with `dflt` set. Its type
parameters are its own and Self: the impl's are not in scope in a trait, so `all_generics` and
`all_gparam_nodes` skip them and `call_decl` has no impl target to unify; Self comes from the
receiver, or for `Type.f()` from a target without type parameters. An impl without type
parameters instantiates its defaults whether they are called or not, as it does its own
methods. Methods are looked up by (head, name), so a type's own method of the same name, found
first, wins (`register_defaults` doesn't register the default then).

Associated types (#107) and calling a method by its trait (#50) came after: "C8.45" and "C8.44".

Tests: compiler/tests/run/default_methods.ei and lib/shapes.ei (inherit, override, Self, generic
methods, associated functions, generic impls, a bound, another module; hand-checked .out),
tests/std/stream.ei (std's helpers as methods), compiler/tests/check/fail/e0602_* (no body, still
missing).

## C8.40: attributes

Wave 5 (#19, research #97; decisions C8, C510-C513). Code: lex.ei (`At`), parse.ei
("attributes": `attribute`, `attributes`, `attach`, `at_attr_decl`, `attr_decl`; fields and
variants), ast.ei (`Attr`, `AttrArg`, `Ast.attrs`, `attrs_of`, IType h=1, Field c), dump.ei,
check.ei ("Attributes": `check_attrs`, pass 6b); tests: compiler/tests/check/{fail,pass}
`*attr*`, compiler/tests/parse_ok/attrs.ei, tests/checks `*attribute*`; docs:
docs/site/reference/attributes.md.

**Syntax.** (C8.60 replaced the bare `@name(...)` with the group `@[name(key = value, flag), alias.name(...)]`.) A group goes before an item (the
newlines after it are skipped), before a record field, a parameter and after a variant's `|`.
`attr name { key: T = default, ... }` declares one: `attr` is an identifier, and a word only
where an item starts with `attr`, a name and `{` (no keyword, so `attr` stays a name; the
reflection call `attr[A](x)` is another place it is read). The lexer's `@` was a bad
character before: compiler/tests/lex/bad_char_at.ei became bad_char_dollar.ei.

**Tree.** An attribute is an `Attr` node (name, qualifier, `AttrArg` list, whether it had
parentheses) and an argument an `AttrArg` (key, value+1; 0 for a bare key). Which node an
attribute belongs to is a side table, `Ast.attrs` (node id -> its Attr nodes in `extra`),
rather than a slot: IFn has none free, and no other pass needs to see them. A declaration is
an IType record with h=1 whose Field nodes have c = default+1. `eiderc parse` prints both
(`attr` flag, `default`, `attribute` children).

**Checking (pass 6b, after constants).** A declaration is a record type like any other (the
type passes register and fill it, so `json(...)` constructs one); 6b checks its keys
(integer types, bool, str: E0822) and defaults (constants of the key's type: E0401, E0822),
then every attribute use of every module, in source order: the name (the module's own
attribute; else, unqualified, the attribute named like an import alias in the module the
alias names, which is how `import json` gives `@json`; else qualified; E0820 with a fix to
the closest name within a third of its length, E0801 for a private one), each key (E0821
with a fix, E0822 twice), each value (a literal or a constant: E0401, E0822; a bare key is
`true` for a bool key, else E0822), required keys (E0822) and the attribute given twice on
one node (E0822). Values are folded like constants into the scratch IR function and kept as
`ALit`s in `Reflect.found` (module, owner node, attribute, values in key order with the
defaults filled in). Nothing else in the checker or the backends reads them: attributes
change no IR and no output, only what comptime reflection ("C8.41") makes of them. A value
may name a comptime constant: while that constant is pending, an evaluator takes the attribute
out of its tree (`Ast.held`, consteval.ei's `hold_attrs`), and reflection that reads it traps
if it runs there, so the constant running it is retried after the one it names.

## C8.41: comptime reflection

Wave 5 (#20, research #97; decisions C520-C525). Code: parse.ei ("comptime reflection":
`ct_for`, `ct_if`, `attr_of`; `x.[f]` in `postfix`; a `comptime for` argument in `args`),
ast.ei (`EReflect`, `EFieldAt`, SForEach g=1, EIf d=1, EArg c=1), check.ei ("Reflection":
`ct_for`, `ct_items`, `field_at`, `ct_field`, `ct_matches`, `ct_call`, `spread_construct`,
`ct_attr`, `reflect_value`, `ct_eval`, `ct_compile_if`, `ct_break`, `ct_try_hint`; hooks in
`for_each`, `expr_raw`, `place_expr`, `root`, `is_place`, `compile_if`, `call_in`,
`construct`, `method_call_in`, `loop_exit`, `try_op`), resolve.ei (`collect_expr`); tests:
tests/run/reflect.ei, compiler/tests/run/reflect_payload_trap.ei,
compiler/tests/parse_ok/reflect.ei, compiler/tests/check/fail `*reflect*`, `e083*`;
docs: docs/site/reference/reflection.md.

**Where it runs.** Reflection is resolved by the checker while it checks a body, which for
a generic function is once per instance with its type parameters substituted: `fields(T)`
there is the instance's record, and what it unrolls is ordinary IR in that instance, so
specializations are cached and compiled like any other and the backends see nothing new.
Every type parameter is therefore a comptime one; no syntax marks it (C520). The bounds pass
(T_PARAM types, "Bounds of generic code") skips a `comptime for` over a type parameter and a
`comptime if` whose condition depends on one: their instances check them. Comptime code that
runs at compile time (a `comptime` constant calling reflective code) is the interpreter's
("C8.11"); reflection itself evaluates nothing but `comptime if` conditions (below).

**Bindings.** A `comptime for` variable is not a local: it is a `CtBind` on `Reflect.binds`
(the field or variant, its type, and the scope depth it was declared at, so a local declared
after it shadows it). Each iteration's body is checked in a loop of its own that runs once
(`S_LOOP` whose step is `S_BREAK`, the label slot holding CT_LOOP): `continue` ends the
iteration, labeled exits count it like any loop, and an unlabeled `break` is E0832.
Diagnostics recorded during an iteration get the help "in the `comptime for` iteration over
field `b` of P" when they have none (#99's "errors name the field").

**Operations.** `x.[f]` is a place (`P_FIELD`, or for a payload field `P_PAYLOAD` after an
`S_TAG` test that traps "`x.[f]`: the value is not variant `V`"), so it reads, assigns and
passes `inout` like `x.name`, and `is_place`/`root` treat it as one (a borrow is not a fresh
value: an early draft registered the read for a drop and freed a String twice, which the
eider-json flatten test found). `f.name` and `f.index` are constants (a str, a usize).
`v.matches(x)` is an `S_TAG`. `attr[A](x)` is an `S_RECORD` of A's type from the values pass
6b kept ("C8.40"), the declared defaults when x has none (zeros for required keys);
`has_attr` a bool constant. `T(comptime for f in fields(T) { e })` and
`v(comptime for f in fields(v) { e })` check the body once per field into a temporary
(`D_VAR`) with the field's type expected, then build the record or variant from them
(`spread_construct`; the `comptime for` must go over exactly those fields, E0830); `T(...)`
with T a type parameter (not `Self`) standing for a record constructs it, and `v(...)`
with ordinary arguments constructs the variant. Inside a `comptime for`, `e?` expects
`Result[<expected>, E]` of e when the function returns `Result[_, E]` (`ct_try_hint`), so a
generic decode call infers its type from the field's; nowhere else, so no existing program
changes meaning (C522).

**`comptime if`.** `ct_eval` computes the condition from the AST: literals, constants
(`cdefs`), reflected names and indexes, attribute values and `has_attr`, `+ - *` (wrapping),
`!`, `&&`, `||` (short-circuit, so `has_attr[A](f) && attr[A](f).name != ""` is fine),
comparisons; anything else is E0832. Only the selected branch is checked (statements and
value forms alike, `ct_compile_if` taking `compile_if`'s place). It does not call functions:
that would need the interpreter to run code whose IR is still being built (C523).

**Errors.** E0830 (a reflection on the wrong kind of thing), E0831 (a comptime-only name used
as a value, or `x.[e]` without a binding), E0832 (a condition not known while checking,
`break`). An error in an iteration is the instance's: a generic body is reported for its
first instance with errors only, as before.

## C8.42: reflective default implementations

0.4.0 (#99, research #97; decision C600). Code: ast.ei (`R_IS_ENUM`), parse.ei (`is_enum_of`),
dump.ei, check.ei ("Derived traits": `trait_derives`, `derived_by`, `derived_trait`,
`derived_method`; hooks in `implements`, `method_call_in`, `instantiate`, `inst_name`,
`call_decl`, `check_attr_use`, pass 7); tests: tests/run/derive.ei,
tests/checks/fail/derive_part_lacks.ei; docs: docs/site/reference/traits.md ("Derived
traits"), docs/site/guide/json.md; eider-json 0.3.1.

**`@[derive]`.** A trait item with the attribute `@[derive]` (built in: no `attr` declares it,
`check_attr_use` accepts it on a trait with no keys and E0820/E0821 apply elsewhere) is a
derived trait. A record or enum has it when no impl of the trait names its type's head
(`derived_by`; a bounded or generic impl for the head also turns it off, so
`impl[T: Enc] Enc for Wrapper[T]` never leaves `Wrapper[X]` half derived). Nothing is
registered for it: there is no impl node, so nothing is instantiated until used.

**Where it applies.** `implements` (a bound: `x: T` with `T: Enc`) answers yes for such a
type without looking at its parts, because a part may be `@[json(skip)]`ped by the trait's
own default. Method lookup falls back to `derived_method` when the type has no method of
that name: a FnDef for the trait's method, made once, with `dflt` set and no impl (`inode`
NONE), so `instantiate`/`inst_name` treat Self as part of the key as they do for an
inherited default (`f.inode != NONE || f.dflt`), `call_decl` takes Self from the caller,
and pass 7 skips it. The three call forms are an instance method (`x.m()`), `T.m()` with T a
type parameter, and `Type.m()` for a type without type parameters or with the expected type.
An impl that defines the method (or inherits the default) is found first by the existing
tables, so the owning package overrides a derived trait by implementing it, wholly or one
method at a time (a type with an impl of the trait is no longer derived, so its other
methods are the trait's defaults, as for any impl).

**`is_enum_type[T]`.** `EReflect` kind `R_IS_ENUM` (b = type): a `comptime if` condition, true
for an enum, false for anything else, unknown for a type parameter (the bounds pass), and an
error as a value. The default body picks `variants(Self)` or `fields(Self)` with it, since
the branch not taken is not checked.

**Errors.** A part without the trait fails where the body uses it, e.g. E0115 "type u8 has
no method `enc`" with the help "in the `comptime for` iteration over field `n` of Cache"
(C8.41's note); a generic body is reported for its first failing instance. No new error code.

**Not done.** A derived trait cannot be implemented for primitives, tuples or List (the
library supplies those impls, as eider-json does); a trait with required methods is not
derived (its methods without a body stay missing: calling one is E0115 on the type).
Associated constants and `eiderc expand` (research #97) are separate work.

## C8.43: `main` returning `Result` (an Err through Show)

0.4.0 (#12; decision C620). Code: check.ei (pass 7: `c.ir.main_show`), ir.ei (`main_show`),
llvm.ei (`main_fn`); tests: compiler/tests/run/main_result_{failure,show,tuple,noshow,record}.ei;
docs: docs/site/reference/runtime.md.

C8.2 printed an Err for an integer, `bool`, `str`, `String` or an enum without payloads and said
`error: main returned Err` for anything else. Now any `E` with `Show` is printed through it:
when pass 7 resolves `main`'s signature and it is `Result[(), E]`, `has_trait(TR_SHOW, E)` is
recorded as `Ir.main_show`. `main_fn` then builds a String with `show_into` (the glue `print`
uses: an `impl Show` found in `Ir.impls`, else the derived one), hands its bytes to
`ei_main_error`, and drops it before the Result is dropped. The fixed cases keep their old
direct paths (so the output of an Err of a plain enum, integer or text is unchanged); an enum
with its own `Show` now goes through it. A `Failure` has `Show` (std/error), so it prints its
chain `outer: inner: root`. An `E` without `Show` (a record with a function field) still
prints `error: main returned Err`; the exit code is 1 in every case, and `E0111` for the
signature is unchanged.

## C8.44: calling a method by its trait

0.4.0 (#50; decision C621). Code: check.ei (`Meth.tk`, `register_impl`, `register_defaults`,
"Calling a method by its trait": `meth_rank`, `pick_meth`, `ambiguous_err`, `meth_cands`,
`trait_call`, `method_call_in`'s `want`, `clash_trait` in `inst_name`, `derived_method`'s `want`),
diag.ei (E0119); tests: compiler/tests/run/trait_call.ei (hand-checked .out),
compiler/tests/check/fail/e0119_*, e0115_trait_call_*, e0405_trait_call_*, e0304_trait_call_*,
tests/checks/fail/e0119_ambiguous_method.ei; docs: docs/site/reference/traits.md.

**Methods carry their trait.** `Meth` has `tk`, the key of the trait whose impl defines the
method or whose default it is (0 for an inherent method). E0107 for "already defined" now
compares `tk` too, so an inherent method and a trait's, or two traits' methods, can share a
name on one type (a name twice in one impl, twice in the inherent impls, or twice for one
trait is still E0107). `register_defaults` registers a default unless the same trait's impl
defines it (it can't); a default hidden by another method of the name is not instantiated
with the impl (`concrete`), only if called.

**Picking one.** `x.m()`, `Type.m()` and `T.m()` collect the methods of the name that fit
(`meth_cands`) and `pick_meth` ranks them: the type's own (0), a method an impl defines (1), a
trait's default (2). The best rank wins; two different traits at the best rank are E0119
(`ambiguous_err`: the help names `Trait.m(value, ...)`, or says to rename for an associated
function, which can't be called by its trait). Before, the first registered won, which could
only differ with a default (an other trait's method hid it, as now).

**`Trait.m(x, ...)`.** The parser needs nothing: it is a method call whose receiver is the
identifier `Trait`. `method_call_in` checks first whether that identifier is a trait (not a
local, constant or type) and calls `trait_call`, which finds the trait's method (E0115 for no
such method, or one without `self`), requires a first argument (E0405) and `inout` exactly
when the method's `self` is (E0304, with a fix to add it), and re-enters `method_call_in` with
the call rewritten as `x.m(rest)` (receiver `n.a` is the first argument's expression, the
argument list starts one slot later) and `want` set to the trait's key. With `want` the
built-in methods are skipped, only the trait's `Meth`s (and `@[derive]` default, `derived_method`)
are candidates, and a language trait with no impl (a derived `Show`) goes through
`trait_method`. A type that does not implement the trait is E0115 ("has no method `m` from
trait `T`"). `want` is a parameter, not state, so the arguments' own calls are unaffected.

**Names.** Two methods of one name on one type would be one IR/C name (`Dog.hello`):
`inst_name` adds the trait (`Dog.Greeter.hello`) for a trait method that has such a sibling,
and nothing otherwise, so no existing name, trap message or profile changes.

**Not done.** `Trait.m()` for an associated function (no receiver to take the type from; two
traits' functions of one name stay ambiguous, E0119); a bound in a generic function does not
choose among several candidates of a concrete instance (call by trait there, as the test
does); a path `Trait.m` as a function value.

## C8.45: associated types

0.4.0 (#107; decision C622). Code: ast.ei (`TAssoc`, `IAssoc`), parse.ei (`ty`'s `T.Item` branch,
`upper_name_at`, `trait_decl`, `impl_decl`), dump.ei, doc.ei (`ty`), check.ei ("Associated types":
`assoc_ty`, `param_assoc_ok`, `traits_with_assoc`, `find_assoc`, `replace_text`; `norm`,
`register_impl`, `resolve_ty`, `has_unbound`, `unify_ast`, `show_ast`); tests:
compiler/tests/run/assoc_types.ei and lib/stores.ei (hand-checked .out), compiler/tests/parse_ok/assoc_types.ei,
compiler/tests/parse/assoc_type_no_eq.ei, compiler/tests/check/fail/e0602_assoc_*, e0107_assoc_*,
e0111_assoc_*, e0605_assoc_needs_bound, e0119_assoc_ambiguous; docs: docs/site/reference/traits.md
("Associated types"); tree-sitter-eider `associated_type`, eider-analyzer's lexical stand-in
(`assoc_item`).

**Syntax.** In a trait body `type Name` declares one; in an impl body `type Name = T` defines
it. In a type position `A.B` where no module alias or namespace is meant (parse.ei's `qualified`
said no) and `B` starts with a capital is a `TAssoc` (a=B, b=A): `Self.Item`, `C.Item`. (The
capital keeps `x as u8.abs()` as before, though `abs` was never a type.) `ITrait` keeps its
`IAssoc` list in [e/f], `IImpl` in [g/h]; an `IAssoc` has the name and, in an impl, `type+1`.
`type` is already a keyword, so the member loops test it before `fn`.

**Resolution at instantiation.** `resolve_ty` of a `TAssoc` looks its owner symbol up in
`tsubst` (a type parameter, `Self`; a type named outright, when it has no type parameters),
then `assoc_ty` scans `timpls` for an impl whose target unifies with the owner type and that
defines the name, and resolves the impl's type node with the unifier's substitution
(`impl[T] ... for Pairs[T] { type Item = (T, T) }` gives `(u8, u8)` for `Pairs[u8]`). More than one
trait defining the name for the type is E0119; none is E0111. Functions are checked as instances
with concrete types, so nothing else in the checker learned about the type: a method of the
impl returns `Self.Item` or `i32` and both are the one type.

**The bounds pass.** The abstract pass (C8.4) checks a generic declaration with T_PARAM types.
There `C.Item` is E0605 unless a bound of `C` declares `Item` (the fix adds the bound when one
trait declares the name), and otherwise the error type, which `same` accepts everywhere, so
the body is neither checked against nor reported for a type nobody knows yet. `has_unbound`
treats `C.Item` as unbound while `C` is, so an argument typed `C.Item` waits for the one that
binds `C`; `unify_ast` binds nothing through it (the resolved type is compared after).

**Impl checks.** `register_impl` compares an impl's methods with the trait's after
substituting the impl's types for `Self.Name` in the text of both signatures (`norm`; a whole-word
replace, so `Self.ItemX` is left alone); an impl that lacks a declared type or defines one the
trait doesn't is E0602 (and a missing one stops the signature comparison, which would only repeat
it), a name twice in a trait or an impl is E0107, and `type` in an inherent impl is E0602.
Default methods of a trait are instances with `Self` set, so they use `Self.Item` as an impl's
methods do.

**Not done.** A bound on an associated type (`type Item: Show`), a default (`type Item = i32`
in the trait), a where clause equating one (`C.Item == i32`), and associated types of the
language's own traits (`Iter` still reads its `Item` off the impl: C8.4). `eiderc doc` shows a
trait's methods but not its associated types. A function never instantiated is not checked for
`C.Item` without a bound, like every other bounds error (C8.4).

## C8.48: floating point (#43)

`f32` and `f64` (decisions C660 to C668; the language rules are in docs/site/reference/types.md).

**Front end.** The lexer (`lex.ei`, `float_tail`) makes a `Float` token of a decimal that has a
fraction (a `.` followed by a digit), an exponent or an `f32`/`f64` suffix; its `val` is the
suffix width and the text stays in the source. After a `.` token only an integer is lexed
(`t.0.1`). The parser's `EFloat` has the token index; a float in a pattern is E0001. A format
spec's `.N` is `EHole.i` (precision + 1), at most 400.

**Types.** `T_FLOAT` with `a` 0 (f32) or 1 (f64); the fixed type ids `F32 = 11` and `F64 = 12`
(after `STRING`), so the checker's well-known primitive names (`W.ints`, indexed by type id:
the six integers, bool, str, `()`, `!`, String, f32, f64) name them like the integers.

**Checking.** `float_literal` reads the literal's text with `std/floatconv` (exact; an infinity
is E0501), the expected type picks f32 or f64, a negated literal flips the sign bit. IR constants
are `O_FLOAT` (the IEEE bits). `binary` handles floats before the integer rules: `+ - * / %`
and the six comparisons become `S_BINARY` on the float type, anything else is E0401; `negate`
is `S_UNARY U_NEG`; compound assignment goes through the same `S_BINARY`; `cast` accepts every
pair of numeric types (an int literal operand to a float target is typed by its size,
`int_lit_hint`). Traits (`lacks`): floats have Copy, Eq, Show and Default and no Ord and no Hash
(`lack_help` explains it); `<` on floats is built in. A float constant pattern is E0401. `const`
takes a float literal only. `List.sum` accepts floats. `{x:.N}` is `B_FMT_FLOAT` with the spec
(precision in bits 52-62, bit 63 set when given); a precision on a non-float, or `#` and the radix
letters on a float, are E0412.

**Lowering** (`llvm.ei`, the block "floating point" at the end of the file; `llvm_abi.ei`).
`float`/`double`; `fadd fsub fmul fdiv frem fneg`, `fcmp oeq une olt ole ogt oge`; no fast-math
flags. `float_cast`: `sitofp`/`uitofp`, `fpext`/`fptrunc`, and float to int as `llvm.trunc`, two
ordered compares with the exact powers of two bounding the type (`ei_trap` "float conversion out
of range" when either fails, NaN included), then `fptosi`/`fptoui`. Constants: `0x...` hex
doubles, `bitcast (i32 N to float)` for f32. Show, print and `{x:.N}` call the runtime
(`ei_str_push_f64`, `ei_print_f64`, `ei_str_fmt_f64` and the f32 forms; core/eider_float.inc,
shared by core/eider_rt.c and core/wasm/eider_rt.c). Programs link `-lm` (`add_libs`).

**C ABI.** `scalar` includes floats (class SSE). A coerced aggregate's eightbyte has the class of
its leaves; an SSE one is `double`, `<2 x float>` (`C_SSEV`) or `float` as clang types them
(`sse_piece`), mixed with INTEGER pieces in `{ T0, T1 }`; `sig` counts 6 integer and 8 SSE
registers. AArch64 (`hfa_count`): one to four floats or doubles is `C_HFA`, `[n x T]
alignstack(8)` as an argument and a result; wasm32: a one-float struct is a float. The test is
compiler/tests/llvm/abi.ei with its C consumer, and a64.sh compares all exports with clang's
AArch64 output for the same prototypes.

**WebAssembly.** `c_scalar` names `float`/`double`; the loader fills in `env.ec_m_*` from
JavaScript's `Math` for the math functions a program calls that the module does not define
(`math_imports`); core/wasm/libc.c has sqrt, floor, ceil, trunc, the bit casts and an exact
`fmod`. compiler/tests/wasm/floats.ei.

**Comptime.** `interp.ei` refuses a function with a float local (E0807): it computes with
integers and would answer wrongly.

**std.** core/libm.ei (the `ec_m_*` bindings, weak libm references in core/eider_core.c),
std/math (methods on f64 and f32, constants), std/floatconv (decimal to bits in integer Eider,
used by the checker, `strings.parse_f64` and `parse_f32`). `compiler/` itself uses no floats; the
seed regenerates for the new front end, and std/strings, which `compiler/` imports, gets
`parse_f64` only after that, in the next commit.

Tests: tests/run/floats.ei (hand-checked .out), compiler/tests/run/float_trap_*.ei,
compiler/tests/check/fail/e*_float_*.ei, compiler/tests/{lex_ok,parse_ok}/floats.*,
tests/std/math.ei and floatconv.ei (157 vectors against strtod/strtof), tests/core/rt_test.c
(the printer against strtod and printf over random bit patterns), compiler/tests/llvm,
compiler/tests/wasm/floats.ei.

## Profiling: `--profile`

`eiderc build|run|test <file> --profile[=cpu,mem,conc]` (main.ei: `profile`, parsed by
`lower.prof_what`; a bare `--profile` is all three; with `--lib` or `--wasm` it is a usage
error) lowers the program through `llvm.program_prof` with `E.prof` set. Everything below is
emitted only then (`e.prof > 0`), so without the flag the IR has none of it
(scripts/test-compiler.sh "profile-off" checks `emit-llvm` of every run test and of the
compiler). The runtime side, the file format and the overhead are docs/runtime.md
"Profiler"; decisions C200 to C206, C449.

- **The runtime.** The driver compiles the core with `-DEI_RT_PROFILE` (`prof`), so eider_rt.c
  includes core/eider_prof.c (and the core objects are cached apart: the argv and
  eider_prof.c's bytes are in the key).
- **Shadow frames** (`function`, `lower.framed`, `prof_enter`). A function whose body calls
  (S_CALL, S_CALLV) or loops takes the next frame of the shadow stack by calling the runtime's
  `ei_prof_enter(id)` at entry, which returns the frame (the function keeps the address of its
  line field and stores lines through it), and pops it with `ei_prof_leave()` (`prof_leave`)
  before every `ret`. The calls are out of line so that the generated code reads no thread-local
  of its own: a thread-local address kept across a task's park is another thread's afterwards
  (decisions C875, C894; `tests/core/tls_park.sh` compiles a profile build for AArch64 and fails
  on any read of the thread pointer). Straight-line code that calls nothing gets no frame: it
  counts for its caller, as if inlined.
- **Lines** (`lower.prof_marks`, `prof_line`): the frame's line is stored before a statement
  that calls, runs a builtin, makes a closure, builds a record with its own Drop, drops an
  owned value or prints, unless the line last stored is the same (`E.pline`).
- **Events** in glue (`prof_ev`): `EI_PEV_COW` in `uniq_` when the buffer is shared (bytes of
  the buffer), `EI_PEV_GROW` in `push_` when it grows, `EI_PEV_REHASH` in `ins_` when it
  rehashes, `EI_PEV_DROP` before a type's own Drop in `drop_`, `EI_PEV_COPY` at each
  `.copy()`, `EI_PEV_REF` when a Ref access overlaps another.
- **The name table** (`prof_init`): `@ei_prof_names` (every IR function's name, index + 1),
  `@ei_prof_file_of`, `@ei_prof_files` (the entry file, then the module files as `ir.files`
  names them), and `@ei_prof_tab` with the selection, the program and the toolchain version
  (`driver.version`: the first line of `<root>/VERSION`). `ei_main_body` calls
  `ei_prof_init(&ei_prof_tab)` after the trap file table; a failed test is unwound by the
  runtime's `ei_test` (`ei_prof_unwind(0)`).

Tests: compiler/tests/profile (memory events at their lines, waits and labels on threads,
CPU samples under labels with a snapshot, a Ref conflict's trap, `EIDER_PROF=off`; also under
ASan+UBSan and TSan), tests/core/prof_test.c (the runtime alone), tests/std/profile.ei
(std/profile without a profiler).

## Language work that lands in `eiderc` (after parity)

Each with a design note, compile-fail tests and new codes:

1. `String` byte access and slicing, `str` byte access; std switches to `String`.
2. Bitwise operators `& | ^ << >> ~` (checked shifts).
3. Unit values `()` / `Ok(())`; `main` returning an exit code; `impl` on built-in types.
4. Package-qualified modules: identity (package, path) instead of file stem; bare imports
   resolved from `eider.lock`; the `deps/` link farm goes away. Done ("C8.3: packages and
   modules").
5. Capability encapsulation. Proposal: `ffi` becomes a property of a *package*, not of call
   chains. A package that declares `extern` functions must be granted `ffi` by its dependers
   in `eider.toml`. Its functions don't propagate `uses ffi` to callers, but they still
   declare and propagate the real capabilities (`fs`, `io`, ...). `core` is the one package
   granted `ffi` by the toolchain. Result: std callers write `uses fs`, never `uses ffi`, and
   the package manager's text scan is replaced by the compiler reporting each package's
   capability use. Done ("C8.5: capabilities per package").
6. Multiple diagnostics per run.

## Milestones

| Id | Scope | Done when |
|---|---|---|
| C1 ✅ | `lex`, `intern`, `diag`; `eiderc lex` dumps tokens | every `.ei` in the repo plus `compiler/tests/lex` agrees with the oracle on lexer errors (JSON); golden dump in `compiler/tests/lex_ok` |
| C2 ✅ | `parse` to the AST arena; `eiderc parse` dumps the AST | every `.ei` in the repo parses; parse errors (E0001) match the recorded positions, including the one-file-per-error-path corpus in `compiler/tests/parse`; golden dumps in `compiler/tests/parse_ok` |
| C3 ✅ | `resolve` + `check` for the v0 language (ints, bool, str, records, enums, arrays, control flow, `inout`, capabilities, const folding), producing the typed IR (`eiderc ir`) | v0 compile-fail and compile-pass tests match |
| C4 ✅ | `lower` + C for v0 (plus non-generic payload enums) against `core/eider_rt.*`; driver (`emit-c`, `build`, `run`, `test`) | v0 run tests match (stdout, stderr, exit code, for `run` and `test`); C is `-pedantic -Wall -Wextra -Werror` clean at -O0 and -O2 and clean under UBSan (ASan/TSan when their runtimes exist) |
| C5 ✅ | S1–S3: payload enums, generics, traits, Option/Result/`?`, tuples, patterns, String/List/Map/Box, closures | all the features `compiler/` itself uses; their tests match (checking ✅, lowering ✅) |
| C6 ✅ | Self-host: stage1 builds stage2 builds stage3; fixed point; commit the seed | `scripts/selfhost.sh` green (stages compile `-Werror`, stage3 passes `scripts/test-compiler.sh`), `scripts/selfhost.sh --from-seed` reproduces the seed with only a C compiler |
| C7 ✅ | Parity: modules/namespaces, FFI/export/`--lib`, threads, WASM, comptime, driver (`test --compile-fail`, cache, `--help`); then record the oracle in `tests/oracle/` and build everything from the seed ("History") | in a clean clone with only a C toolchain `verify.sh` ends ALL GREEN and `selfhost.sh` prints SELF-HOSTED |
| C8+ | See "C8 plan: the backlog" (waves 1–5). Language work above, the parity quirks in "C8 candidates", then std and package-manager rework; comptime by an IR interpreter instead of a C compiler ("C7: comptime") | per feature |

## C8.46: capability polymorphism

Function types carry a capability set (#46). `Ty` has a fourth slot `c`, the mask (bit i is
`types.cap_name(i)`; `ffi` is never in a mask, because it stays inside its package); `c = 0`
is the plain fn type, which every program written before this had, so its ids, names and
messages are unchanged. A fn type with a nonzero mask is interned apart (`Types.fncaps`) and
shows as `fn() -> T uses io + fs` through `types.show_caps` / the checker's `tsc` (plain `ts`
and lowering's old name hash leave it out; lowering names types with `show_caps` so two fn types
that differ in capabilities are two C types of one layout).

- **Syntax.** TFn `h = 1`, `[i/j]` = Cap nodes (names joined with `+`; a comma would end a
  parameter), not parsed in the result type of a `fn` declaration (`P.in_ret`). A GParam with
  `e = 1` is `uses E`.
- **A capability parameter** is a generic parameter whose value is a `T_CAPS` type (ids
  `CAPS0 + mask`, all 512 made by `types.new`). It is bound like a type parameter: `unify_ast`
  of a TFn node with `uses` against a fn value's mask (`unify_caps`) takes what the listed
  capabilities and the bound parameters don't cover into the first unbound or bound parameter
  (the union over the arguments), an unbound one is the empty set, and `instantiate` keys the
  instance by it. `resolve_ty` (`fn_cap_mask`) and `signature` read `c.tsubst`, so an instance
  has concrete caps, is checked with them (E0201 inside the body if the callback needs more),
  and `abstract_bodies` (which keeps only E0605) binds it empty. At the call, the callee's
  needs are its declared capabilities with the parameters expanded.
- **Values.** A closure's type has the mask of the capabilities its body used (`C.used`, set
  by `use_cap` at every capability check) and is the expected type when it fits; a named fn
  value has its instance's. `same` and `unify` accept a value for a type when the signature is
  equal and either mask is 0 or the value's is a subset (`fn_sub`); the closure and function
  value take the expected type's id so plain types stay plain. A closure is still checked with
  the capabilities of the function that writes it.
- **Calls.** A fn value call needs its type's mask (`call_value`; E0201 "call to `f`"). A plain
  fn parameter's argument that carries a mask needs it at the call ("passing this function to
  `g` requires capability `io`", E0201) because the callee calls it unchecked.
- **Not done.** Capabilities of a trait method's implementation per type parameter; masks inside
  generic arguments are invariant (`List[fn() uses io]` is not `List[fn()]`); `uses` in the
  result type of a declaration; an explicit empty `uses`.

## C8.47: `dyn Trait`

A trait object (#18): a value of any type that implements a trait, called through a table
of its methods. The type is `T_DYN` (a = the trait key's prefix, b = its symbol; syntax TDyn
`dyn Name`, `dyn` a word only before a trait name, so it stays a name elsewhere) and has a fn
value's layout: five pointers, the environment (a heap block holding the value), the vtable
where a fn value has its code, and the environment's drop, clone and own. So it owns its value,
a copy clones it, a drop runs the value's `Drop`, and every place that treats `T_FN` as an
owned handle (layouts, glue, `owns`) treats `T_DYN` the same; it has no equality, order, hash or
text.

- **The rule** (`dyn_rule`, printed as the help of E0607): every method takes `self` or `inout self`,
  has no type parameters and mentions `Self` only as its receiver, none has another `inout`
  parameter, the trait has no associated types. A language trait is never `dyn`. Types are
  resolved before traits are registered, so `resolve_ty` looks the trait up in the items
  (`find_trait_item`).
- **Coercion** (`coerce_dyn`) happens in `expr` when the expected type is a dyn type and the
  value's is not (a `let` with a type, an argument, a result, a field, an element, `Some(x)`
  where the payload is expected, `x as dyn T`): the type must implement the trait (E0601), and
  for each method of the trait it finds the impl's instance as a method call does (own impl,
  inherited default, derived default) and makes `dyn_thunk`, a closure body `(env, inout self,
  args...)` that calls it with `self` read from (or, for `inout self`, as) the environment
  block. Every capability of the instance must be in the trait method's declaration (E0608).
  S_DYN holds the value (moved), an empty closure body capturing it (`dyn_holder`, whose
  environment glue is the dyn value's) and one integer operand per method, the thunk.
- **A call** (`dyn_method`) is S_DYNCALL: the method's index, then the arguments. It needs the
  capabilities of the trait's declaration, and `inout self` needs an assignable receiver.
- **llvm.ei** (`dyn_value`, `dyn_vtable`, `dyn_call`, separate from `closure`/`callv`): the
  vtable is a private constant (`@.m<n>`) of the thunks' addresses, the call loads the slot
  and calls it in a closure body's convention with the environment as both its first
  argument and `self` (the value is the environment's first member, so they are one address).
- **Not done**: `dyn` of a trait with generic methods or associated types (the rule), several
  traits in one `dyn`, upcasting, comparing or printing a dyn value, comptime (`cannot use a
  `dyn` value`).

## C8.49: in-place List operations (#16)

`insert(i, x)`, `remove(i) -> T`, `truncate(n)`, `remove_range(a, b)`, `extend(ys)`, `swap(i, j)`,
`slice(a, b) -> List[T]` and `List.filled(x, n)` (decision C800). New builtins B_LIST_INSERT ..
B_LIST_FILLED (ir.ei), method names interned after all earlier symbols (`well_known`), so no
earlier symbol moves; `insert` and `remove` on a List were not method names before (they were a
Map's), and an impl on a List can't use any of them (E0116).

- **Checking** (`heap_method`, `heap_static`): the first six take a writable receiver as a place;
  `insert` and `extend` move their argument in (`take`), so `xs.extend(xs)` clones the List
  first and the unshare below copies once; `remove` returns the element, owned; `slice` borrows
  the receiver. `List.filled`'s element type comes from the expected List type or the value; the
  count is a `usize`.
- **The protection rule**: `insert`, `remove`, `truncate`, `remove_range` and `extend` are in
  `resizes` (E0308 with a reference into the List alive); `swap` is not noted as a write at all:
  it frees and resizes nothing, and a reference is its place, so it reads the element now there.
  Tests: `tests/checks/fail/e0308_{insert,remove,truncate,extend,remove_range}_list_while_referenced.ei`,
  `tests/checks/pass/pass_list_inplace.ei`.
- **Lowering** (`list_ops` in llvm.ei, inline at the call, no glue kind): the receiver's buffer is
  made unique (`uniq_call`) first; bounds are checked (`index out of bounds`, `slice out of
  bounds`, at the call's line); `insert` and `extend` open a gap with the runtime's `ei_list_open`
  (grow, then `memmove` of the tail; core/RUNTIME.md) and copy or clone into it; `remove` copies
  the element out and `ei_list_close`s; `truncate` and `remove_range` drop the elements that go
  (a loop, only when the element type owns heap data) before `ei_list_close`; `swap` goes through
  a temporary; `slice` and `filled` allocate a buffer and clone (one `memcpy` when the element
  type owns nothing). The comptime interpreter ran none of them until 0.10.3 ("comptime evaluation
  can't run this builtin"); since then `list_edit` in interp.ei runs them with the same checks and
  messages ("C8.11", "0.10.3").
- **Views are not done.** `slice` copies. A view sharing the buffer needs an offset in every
  List (the count lives in the header before `data`), a read-only type and rules for views that
  outlive their List: left open in #16 and in decision C800.
- Tests: `compiler/tests/run/list_inplace.ei` (hand-written `.out`; counting allocator, ASan and
  UBSan clean), `trap_list_remove.ei`, `trap_list_slice.ei`. std/stream's `BufReader` compacts with
  `remove_range` and appends a chunk with `extend`; `tail` and `part` are `slice`s.

## C8.50: `List[u8]` across the core ABI (#63)

An `extern "c"` parameter may have type `List[u8]`, plain or `inout` (decision C801); an `export`
still may not (E0803, text unchanged). `check_ffi_sig` skips such a parameter; `call_fn` in
llvm.ei expands it to two C arguments, the address of the bytes and the length (`ptr, i64`), after
`uniq_call` for an `inout` one, and declares the extern with the expanded signature. So
`extern "c" fn ec_out_copy(inout dst: List[u8], from: i64) -> i64` is C's
`int64_t ec_out_copy(uint8_t *dst, uint64_t n, int64_t from)`. core/ABI.md "Bulk transfer"
has the contract; compiler/tests/run/ffi_bytes.ei the test. The module that binds them
(core/sys.ei) can use them only after the seed knows the feature (seed/README.md "The rule").

## C8.51: `Task.catch` (#54)

`Task.catch(f)` with `f: fn() -> T` (no parameters, borrowed like `Mutex.update`'s closure) is
`Result[T, String]`: `Ok` of its result, or `Err` of the text of the trap that ended it
(decision C803, core/RUNTIME.md "Containing a trap"). B_TASK_CATCH; `task_catch` in check.ei
instantiates the prelude's `Result` with `T` and `String`; the glue kind GK_CATCH makes
`catchrun_R(fv, slot)` (calls the closure, keeps its result in the slot) and `catch_R(f)`
(runs `ei_try(catchrun_R, f, slot, &msg)` and builds the Result). It needs no capability (it
starts no thread). The interpreter refuses it (what a catch contains differs in a WebAssembly
module, and the frames it abandons are not unwound: "C8.11", "0.10.3"). Tests: compiler/tests/run/task_catch.ei, and
tests/std/task_trap.ei for std/task.

## C8.52: seeded Map hashing (#55)

`Map` hashes keys with SipHash-1-3 under a key kept in the Map (decision C805). The map type grows
two words after `used` (`key0`, `key1`; llvm_abi.ei, `tdef`, leaves), `0` until the first
insert, when `ins_` calls `ei_map_seed` (`find_` on an empty Map never hashes). `hash_val` takes a
`seed` (a pointer to the two words, empty for the old unseeded hash that `x.hash()` uses): text
goes to `ei_sip13_str`, integers, bool and `()` to `ei_sip13_w`, and the kinds that have a hash
glue get a second glue `shash_T(x, key)` (GK_SHASH, `g_hash(seeded)`) that folds every part with
`ei_sip13_w2`; a user's `impl Hash` result is passed through `ei_sip13_w`. `slot_of` takes the
key; `find_`, `ins_` and the rehash use the map's. `Map.deterministic()` (B_MAP_DETERMINISTIC)
is `Map.new()` with the key set to the constants `EI_MAP_DET_K0/K1`. The interpreter's Maps
keep the old hash (it never needs the same order as a built program: the order is
unspecified now), so compiler/tests/run/comptime_interp.ei folds Maps with an operation that does
not depend on the order; a `Map.deterministic()` is hashed with SipHash under the fixed key there
too since 0.10.3 (`shash`, `key_hash` in interp.ei), so its order is the built program's. Tests: compiler/tests/run/map_seeded.ei, tests/core's SipHash vectors,
tests/bench/map.ei (scripts/bench.sh).

**Byte lists** (#290, decision C984). The walk costs two SipHash runs per element, so a `List[u8]` key was
hashed some 20 times slower than text of the same length, and compared one byte at a time.
`shash_` of a `List[u8]` is now one call of `ei_sip13_bytes`: the bytes in one go, also for a byte list inside a
record or another List. Under the fixed key of `Map.deterministic()` it is the old walk
(in C, but step for step), because that order is promised and `shash` in interp.ei gives the same;
any other Map's order is unspecified. `hash_` (`x.hash()`) is unchanged. `eq_` of a List of
integers of any width compares the bytes (`ei_bytes_eq`, a memcmp). In WebAssembly every Map has the fixed key, so
there only the comparison is faster. Test: compiler/tests/run/map_bytes_keys.ei (its output is the
earlier compiler's).

## C8.53: closures capture by reference (#4)

A closure literal that is the argument of a call which runs it before returning captures
each variable it uses by reference (decision C763): `closure_arg`'s callers, that is the
List combinators `map`, `filter`, `fold`, `for_each`, `any`, `all`, `Ref.read`/`update` and
`Mutex.update`. Any other closure (stored, returned, passed to a function of the program's own,
spawned, built by `||` in a `let`) captures a snapshot as before.

- **Checker.** `closure_arg` sets the hint's `noesc` when its argument is a lambda; `lambda`
  marks each `Capture` `byref` (not for `()`-typed variables). The environment operand of a
  by-reference capture is the variable's place (or, for a reference, the place it names)
  plus `ARG_PLACE` instead of a cloned read; the capture's local is `L_CAPREF`, and a
  captured reference still counts as a use of it (`ref_note N_USE`), so the protection rule
  sees it where the closure is made. A closure can't write a captured variable either way
  (E0303; the help no longer says "its own copy").
- **IR.** `L_CAPREF` is a capture whose local *is* the enclosing place: the environment holds
  its address. `S_CLOSURE` takes `ARG_PLACE` arguments for them. Comptime (`interp.ei`)
  reads the place's value into the environment, which is the same thing for a closure that
  runs before its call returns.
- **LLVM.** The environment slot of such a capture is one word (`env_ty`), stored with the
  place's address (bounds checks of the place run first, like any `ARG_PLACE`); at entry the
  body loads it into the capture's local, so every read in the body goes through the pointer.
  The environment's drop, clone and own glue leave the word alone. A local whose address is
  taken this way is not an SSA value (`scan` counts a place argument as placing it).
- **Why it is sound.** The closure value dies when the call returns, the call's receiver and
  other arguments are evaluated before it, and nothing else runs meanwhile: the closure
  can't write what it captured and the combinators write only their result. A pointer into a
  List's buffer stays valid for the same reason (no write on that path happens while the
  closure runs, so copy-on-write never moves the buffer).
- **Tests.** `tests/run/closure_ref.ei` (strings, records, lists, a reference, `inout`
  parameters, nested closures, `Ref.update`, stored and returned closures still snapshotting),
  `tests/checks/fail/e0308_closure_captures_reference.ei`.

## C8.54: read-only references through heap memory are pointers (#1)

A `let` reference (and a pattern binding of a place scrutinee) that is read-only and whose place
goes through a buffer a List, a Box or a record with its own Drop owns (`orders[i]`,
`h.shapes[1]`, `o.items`) is a pointer, no longer a place re-derived at each use (decision
C764). A reference that only reaches into the variable's own storage (a field of a local, an
array element, an enum payload) stays a re-derived
place, as C8.6 chose: there the C compiler computes the same address. (Until 0.10.2 every
mutable alias, `let mut` and `mut x`, was a re-derived place too: "C8.113".)

- **IR.** A new local kind `L_REF` holds the address and `S_ADDR dst := place` sets it; the
  reference's place is `P_LOCAL(dst)`, so field and index steps on it start from the pointer,
  with no bounds check (the binding's `S_CHECK` did it). The place of a reference taken
  through another pointer reference is rewritten to the variable's own place
  (`subst_ref_root`), so the protection rule and the refreshes see one root.
- **Refresh.** Copy-on-write moves a buffer when a write un-shares it, and a write to
  `orders[0].qty` un-shares the buffer of `orders` while `o = orders[1]` points into the old
  one. The protection rule's backward liveness pass (`protect`) already knows the references
  live after each noted write; for each pointer reference it finds live there,
  `refresh_needed` says whether the write goes through a buffer the reference's path shares
  (and is not a prefix of its heap path, which is an E0308 while the reference is live), and
  `strip_notes` then puts an `S_ADDR` of the same place after the write statement, oldest
  reference first. Only live references are refreshed, so a dead one never re-derives a place
  that may no longer exist. Loops, branches and `break`/`continue` are covered by the
  liveness fixed point.
- **LLVM.** The slot is a `ptr` alloca (never an SSA value: `scan` places it); reading through
  the reference loads it (`paddr` of a `P_LOCAL` whose local is `L_REF`). No debug variable
  is declared for it. Comptime (`interp.ei`) keeps the place id in the local and resolves
  paths through it, so it sees the variable's current data without any pointer.
- **Tests.** `tests/run/ref_pointer.ei` (a record with its own Drop shared with a List, so
  that the writes to its other fields un-share its buffer under a reference into it: scalar and
  String fields, an `inout` call, a loop, a branch, an enum payload in its List; since 0.7.7 the
  writes to *other elements* of a List are E0308, so the buffers only move under writes to
  places the reference does not overlap), run at -O2 under the sanitizers by test-compiler.sh;
  `tests/bench/refs.ei`.
- **Mutable aliases** are pointers since 0.10.2: "C8.113".

## Testing

- Golden dumps per pass (`lex`, `parse`, `ir`), regenerated with a bless flag and
  reviewed in diffs.
- Differential testing against the recorded oracle: the observable behaviour (diagnostics,
  stdout, stderr, exit code, headers, wasm loaders) of every program in the suites must match
  `tests/oracle/` ("C7: recording the oracle"). Expected
  behaviour changes only through `BLESS=1 sh scripts/test-compiler.sh` and a reviewed diff.
- Unit tests in Eider `test` blocks inside `compiler/`.
- Fixed-point check in `scripts/selfhost.sh`.
- Deliberately fixed bugs (listed in `LEARNINGS.md`) each have a run test in eiderc's suite
  with hand-written expected output, so the compiler is held to the correct behaviour rather
  than the recorded one.
- `scripts/fuzz-check.sh`: crash and consistency fuzzing, plus `check --json` against the seed.
- Every run test built through the LLVM backend at -O0, at -O2 under UBSan, with ASan and
  TSan and with the runtime's allocation count, against the oracle; the emitted IR is
  deterministic (also from another directory).

## Layout

```
compiler/
  eider.toml          package `eiderc`
  main.ei             CLI (`eiderc --help`)
  source.ei  lex.ei  intern.ei  ast.ei  parse.ei  resolve.ei  types.ei  fold.ei  pats.ei
  check.ei  ir.ei  lower.ei (C names and layouts)  diag.ei  driver.ei  consteval.ei  suite.ei  sha256.ei
  build.ei            units, the object and link caches, the job runner, eviction ("C8.27")
  lock.ei             eider.toml and eider.lock for package imports ("C8.3")
  ide.ei              the IDE analysis API (`eiderc ide`; "IDE analysis")
  front.ei            every syntax error at once ("Front-end recovery")
  doc.ei              the API description (`eiderc doc`; "Documentation: `eiderc doc`")
  llvm.ei llvm_abi.ei the backend, and its C layouts and C conventions (x86-64, AArch64, wasm32; "Backends")
  llvm_units.ei       the module cut into units ("C8.27")
  wasm.ei             `build --wasm` and `--wasm-core` ("C7: WebAssembly")
  tests/              pass-level golden tests (lex, lex_ok, check, ir, run, wasm, export, ide, pkgs, ...)
tests/oracle/         the recorded expected results (scripts/test-compiler.sh, BLESS=1)
```

`compiler/` depends on `core` and `std` only.

## C8.55: `comptime embed` (#102)

Decision C807. Code: `consteval.embed_all` and `embed_read`, called by `eval_one` before the
evaluator is built; tests: tests/run/embed.ei (data in tests/run/embed/),
tests/checks/fail/e0807_embed_*.ei.

In the arena nodes of a comptime constant (those after the previous item, up to the constant),
every `ECall` named `embed` (unqualified) with one `EArg` whose expression is an `EStr` is
rewritten in place to an `EStr` holding the file's text (pushed to the module's `strs`), so
the constant's expression, `embed("f").len()` or `parse(embed("f"))`, evaluates as ordinary
code over a literal. A call with any other argument is E0807 ("`embed` takes one string
literal, the path of a file"). The path is joined to the directory of the module's file and
canonicalised (`fs.canonical`, which resolves symlinks); it must lie under the canonical
directory of the module's package (`Pkg.dir`; the file's directory when `Module.pkg` is
`NOPKG`), be a file, be readable and valid UTF-8 (`utf8.valid`): otherwise E0807 "`embed("p")`
failed: <why>" at the call. The rewrite happens once (a retried constant sees literals).
Cache: nothing extra is needed. The text is spliced into the program like any comptime value,
so the unit hash of the code that holds it changes with the file; the interface hash of a
module that exposes the constant too. `embed` is reserved inside comptime initializers: a
user function with that name is shadowed there. `List[u8]` data is C8.87. Not done: an analyzer
dependency edge from the source file to the data file (the analyzer re-analyses when the source
changes, not when only the data file does).

## C8.56: `eiderc lint` (#113, #85)

Decision C808. Code: lint.ei (registry, levels, `@allow`, report), check.ei (`C.lint`, `use_cap`,
`lint_hit`, `is_result_ty`, the `@allow` case of `check_attr_use`), lock.ei and resolve.ei
(`[lints]` in `Manifest` and `Pkg`), main.ei (`lint`, `run_lint`, `package_entry`), ide.ei
(`Analysis.lints`); tests: compiler/tests/pkgs/lints and lintsbad (`// pkgtest: lint ...`),
tests/checks `*allow*`, compiler/tests/ide/lint.ei; verify.sh's lint line.

**Collection.** The checker is the only pass that knows types and which capability a body
needs, so it records while it checks. `use_cap` (called wherever a capability is demanded of
the body: a call, a spawn, `print`, a loop's iterator, a fn passed or used as a value, a clock
read) also sets a bit in `C.lint.used`, which unlike `C.used` is not reset by a closure: a
closure's uses count for the function that makes it. `check_fn` resets it before a body and
pushes a `CapRec` (module, fn node, mask) after a body that checked without error, once per
instance, so `unused_uses` unions the instances of a generic function and a generic function
never instantiated is not judged. The type-aware lints call `lint_hit`: `unused_result` in
`compile_value` for a discarded statement value of type `Result`, `needless_copy` in
`trait_method` when the receiver of `.copy()` is a fresh value (`PV.op`). A hit is noted once per place.

**Levels and report.** `lint.findings` takes the checked program, the package of the entry
module and the command-line settings, and returns the findings of that package's modules in
module order and position. Each is level-resolved (`level_of`: defaults, then the package's
`[lints]` in file order, then the options; `all` < group < lint), dropped when allow or
silenced by `@allow` on the fn or on the impl or trait holding it. `[lints]` entries naming no
lint or with a level other than allow/warn/deny make `eiderc lint` exit 2 with the message.
`unused_uses` reads the declared names from the `uses` clause (only io, clock, fs, net,
threads, python, js and wasm: not `ffi`, not a capability parameter), skips methods of trait
impls and traits, and gives each unused name a finding at its position; the fix
(`clause_fix`) rewrites the clause on its line without the unused names, or removes ` uses ...`
when none remain. Human form is `warning[lint]: ...` or `error[lint]: ...` (diag.render) and a
count line on stderr; `--json` is diag.json's object with `lint` and `level` first.

**Using it.** `compiler/eider.toml` denies `unused_uses`; the unused capabilities lint found
there were removed by its own fixes (`compiler/`, and `Token.cancel_case` in std). verify.sh's
compiler leg runs `eiderc-next lint compiler/main.ei`. Not done: the needless_copy fix (the
analyzer would need the `.` position), copy and cycle lints (#11), lints for dependencies,
`--deny warnings` as a spelling of `--deny all` after `--warn`.

## C8.57: `eiderc expand` (#103)

Decision C809. Code: check.ei (`check_fn` wraps `check_fn_body`; `ct_for` and `ct_compile_if` set `C.lint.refl`;
`joined_help`), lint.ei (`Collected.refl`, `reflective`, `Refl`), ir.ei (`put_fn`, `dump_fns`), main.ei
(`run_expand`, the `Args.filter` word after the file), ide.ei (`Expansion`, `Analysis.expansions`);
tests: compiler/tests/pkgs/lints/expand.ei and expand_error.ei, the `lints` session of eider-analyzer.

A specialization of a reflective body is not source: the checker unrolls `comptime for` straight into
IR (C8.41), so there is no text of it to print but the IR. `check_fn` clears `C.lint.refl`, checks the
instance, and if the flag was set (some `comptime for` or `comptime if` ran in it) keeps `Refl(ir fn,
module, declaration node)` and appends `while specializing `<ir name>` (`eiderc expand` prints it)`
to the help of every diagnostic recorded meanwhile and of the returned error. `eiderc expand FILE`
checks the program (the errors stop it as for `check`) and prints `ir.dump_fns` of those instances;
with a name, of every IR function whose name contains it, reflective or not (exit 1 when none).
The language server: `Analysis.expansions` has the same texts with the declaration's position; the
analyzer's `eider/expand` request picks those from the declaration at the cursor (or whose name starts
with the type's at the cursor). The IDE has no new go-to-definition to add: a call of a derived method
resolves to the trait method in `refs` (tests/run/derive.ei's ide dump).

Source text and the requesting call came after: "C8.76".

## C8.58: testing for services (#30)

Decision C810. Code: core/eider_rt.c (`ei_test`, `ei_tests_done`), main.ei (`--filter`, `--bench`,
`--fuzz`, `test_env`, `test_flags`), driver.ei (`run_llvm`'s `envs`), pkgtest.ei (forwards the options),
std/testing.ei (`table`, `bench`, `fuzz`, `fuzz_cases`, `benching`, `temp_dir`, `remove_dir`);
tests: tests/run/testing_tools.ei (the library functions), compiler/tests/driver/testopts.ei with
scripts/test-compiler.sh "test options" (the options: a filter's summary, `--bench`'s runs, `--fuzz N`'s inputs,
a fuzz failure's report); eider-http's `http/testing` and tests/testing_test.ei.

The filter is decided at run time, by the program, from the environment: the test driver is the same
for every filter, so the cache and the compile are shared, and `eiderc test` with no file passes the
flags on to each file's `eiderc test`. A filtered-out test prints nothing; the summary counts the
tests that ran and says how many were filtered out after `failed` (pkgtest's summary reader, which
looks for ` tests, ` and ` failed`, is unaffected). The options reach the program by `env NAME=value
program` because the C core has no `setenv`. Benchmarks and fuzz targets are library functions over
`test` blocks rather than new item kinds: no grammar, tree-sitter or analyzer change, and a
benchmark is a smoke test in a plain run. A fuzz case is reproducible from (seed, case number); the
generator draws a length up to 64 and random bytes, case 0 being the empty input.

Not done: `eiderc test` discovering `bench`/`fuzz` as separate kinds, the
timing statistics of a benchmark (median, spread), and a fuzz corpus directory on disk.


## C8.59: std/cli (#114)

Decision C811. Code: std/cli.ei; tests: tests/run/cli.ei. **Moved out of std in 0.7.3 (C896)**: the
code and tests are now the eider-command library's (`command.ei`, `tests/command_test.ei`), the attribute
`cli` became `command` (an attribute is named after the package that declares it, so `import command`
gives `@[command(...)]`), and `cli.command` became `command.subcommands`. The text below describes the
design as it was in std.

`record_of[R](inout st)` is `R(comptime for f in fields(R) { value_of(inout st, f.name, attr[cli](f).name,
.short, .help, .default) })`, the "building values" form of reflection with the argument's type
inferred from the field. `value_of[F: Value]` walks the arguments before `--` for its own flag (long,
`=`, short, `--no-` for a flag type), marks the words it used, falls back to the attribute's default
text, and parses with `F.parse`; everything it finds wrong goes to `State.problems`. `finish` then
turns a `--help` into `Error(help = true, usage)`, an unused word that starts with `-` into an unknown
flag, and the rest (and the words after `--`) into `Parsed.rest`. The spec list for the usage is
filled by `value_of` as it goes, which is why it never returns an error early. `command[C]` goes over
`variants(C)`, matches the first word with the variant's kebab-case name and builds the variant from
a `record_of` per payload field. Limits found: attributes are not allowed on a variant's payload
fields (so a subcommand's flags are a record); explicit type arguments in a call are not syntax; the
float parser's error text is std/strings'. Not done: std/config loading a typed record (the reflective
form announced in its header), shell completions, flag groups and aliases, environment fallbacks.


## C8.60: grouped attributes, the only form (#155)

Decision C813. Code: compiler/parse.ei (`attributes`, `attribute`), compiler/migrate.ei
(`run_attrs`), scripts/migrate-attrs.sh; tests: compiler/tests/parse_ok/attrs.ei,
compiler/tests/check/fail/attr_bare.ei.

An attribute is written `@[a, b(key = value)]`; the bare `@name(...)` is gone. `@[` opens a
comma-separated list and ends at the matching `]`; the list may span lines, and several groups may
follow one another. A group stands inline before the thing it applies to, or alone on the lines above
it. It applies to an item, a record field, an enum variant or a fn parameter (before `inout`); the
checker validates and records it for all of them (`ast.attrs`, keyed by the node), and only
reflection reads the ones on fields, variants and types. `@` followed by anything but `[` is the
parse error ``expected `[` after `@`: attributes are written `@[name(...), ...]` ``. Every attribute
node now starts at its own name (it started at the `@`), so a diagnostic about the second attribute of
a group points at it.

No lookahead is needed: `@[` cannot mean anything else, unlike a bare `[...]` (indexing, list
literals, generics, comma-free fields). `eiderc migrate-attrs <file> [--json]` rewrites a file (or a
Markdown file's ```eider blocks) with each bare attribute in the new form, joining the ones in a row on
a line into one group; `scripts/migrate-attrs.sh` runs it over directories. No other code in
compiler/, core/ or std/ used an attribute, so the seed needed no staging (seed/README.md,
"Bootstrapping a change in what source means"). `eiderc fmt` works on tokens and needed no change: a
group is an open bracket like any other. Attributes on enum variant payload fields came in 0.10.0
(#173): the parser attaches the group to the VField node, `bind_owner` gives that node for a
payload field of `fields(v)`, and a key's `@[key(on = ...)]` is checked against its type.

## C8.61: std/serialization, the data model and its traits (#100)

Decision C814. Code: std/serialization.ei; tests: tests/std/serialization.ei.

Serialization is split in two halves that meet in a data model of ten kinds: bool, signed and unsigned
integer, float, string, bytes, option, list, map with string keys, record, variant, and time (a
`time.DateTime`, a calendar time with an offset). `Serialize` and `Deserialize` are the traits of types;
`Serializer` and `Deserializer` are the traits of formats, and a format never sees a user type.

A `Serializer` is written to, event by event (`begin_list`/`end_list`, `begin_map`/`key`/`end_map`,
`begin_record`/`field`/`end_record`, `begin_variant`/`field`/`end_variant`, the scalars, `none`,
`merge_next`), and every call can fail, so a TOML writer can refuse an absent option in a list at the
element. An absent option is `none()`; a present one is just its value (so `Some(None)` and `None` are
one thing in the data model, as in JSON). A variant without fields is a `string`.

A `Deserializer` is not a pull parser but a cursor on one value of a document that is already parsed
(`kind`, the `read_*` of the scalars, `len`, `at(i)`, `get(key)`, `key_at(i)`, `value_at(i)`), small and
freely copied; `at`, `get` and `value_at` return a cursor of the same type, with the path extended. This
is what makes a record readable in any order of members, a missing member an error naming the path, and
an unknown member detectable, without a mutable decoding state; the price is that a format parses the
whole document first (what eider-json and eider-toml do anyway). A genuinely streaming reader is a
different trait that can sit beside this one. Errors are one type, `serialization.Error { path, msg }`, for
every format, with `error_text`, `expected` and `fail` to build them.

Choices made on Claude's recommendation, and why: the traits are separate for the two directions (a type
can be one only, as in the issue); a map's keys are strings (`Map[String, T]` has the implementations; a
key that is not text has no meaning in JSON or TOML); a `Kind` and a `Value` have `K`/`V`-prefixed
variants, because variant names are unique in a module and a variant called `List` hides the type; bytes
are their own type, `serialization.Bytes`, since a `List[u8]` is a list of numbers; there is no `f32` yet
because the language has no use for it here (`f64` is the float of the data model). `Value` and
`ValueSerializer`/`ValueDeserializer` are the format called "value", complete enough to test a type
without a text format and to move data between formats. The explicit-type-argument form
`from_string[T](s)` is not syntax in Eider (a call takes no type arguments), so a reader's result type
comes from the expected type: `let r: Result[T, serialization.Error] = serialization.from_value(v)`.

## C8.62: opt-in derivation, `@[derive(Serialize, Deserialize)]` and the tree check (#156)

Decisions C815 and C816. Code: compiler/check.ei (`opted_in`, `derivable_named`, `check_derive_trees`,
`tree_lacks`, `attr_named`'s fallback); std/serialization.ei (the attributes and the derived bodies); tests:
tests/std/serial_derive.ei, tests/run/derive.ei, tests/checks/fail/e0833_*.ei.

**Opt-in.** C8.42 gave every record and enum the default methods of a `@[derive]` trait. Now `@[derive]`
on a trait only makes it derivable, and a record or enum has it by derivation only when its declaration
says `@[derive(Trait, ...)]` (the name of the trait; `derived_by` asks `opted_in`) and no impl of the
trait names the type. `@[derive(...)]` on a record or enum takes trait names (E0821 for a name that is
no derivable trait, E0822 for `key = value` or a placement elsewhere); on a trait it still takes none.
Nothing else about the mechanism changed: the default bodies are specialized per type like before.

**The tree check (E0833).** A derived body goes over the fields, so every part must have the trait. The
body would find a missing one only when it is specialized, deep in generic code. After the attributes
are checked (pass 6b), `check_derive_trees` goes over the fields of each type that derives a trait and
names the first part that lacks it, with the path: `Checkout.session: type Session is not Serialize`
(`Shape.Circle.r` for a variant's field), and the fixes. A part has the trait when an impl is written
for its type or the type derives it; `List[T]`, `Box[T]`, a `Map[String, T]` (a Map's key must be a
`String`) and any generic type with an impl are looked into for their type arguments; a type
parameter is not (its instances are checked). A field with a bool attribute key `skip` set is not a
part. The specialization still reports its own error afterwards (E0115 inside the body); the first
diagnostic is the tree check's.

**Serialization.** std/serialization declares the traits `Serialize` and `Deserialize` as `@[derive]` with
reflective defaults (`serialize_record`, `serialize_enum`, `deserialize_record`, `deserialize_enum`), so
`@[derive(Serialize, Deserialize)]` (one direction alone is fine) is all a type needs. The attributes are
declared there too: `serialization(name, skip, default, rename_all, tag)` for every format, and `json` and `toml`
with the same keys plus `flatten` and `unknown` (json) or `unknown` (toml), which win over `serialization` for
their format when set (a non-empty text, a true flag: a format cannot switch a neutral `skip` off). A
name `serialization`, `json` or `toml` that no module of the program declares or imports as an alias resolves
to std.serialization's (`attr_named`), so `@[json(name = "x")]` needs no `import json` of the right library; an
unknown key is E0821 like for any attribute. The derived bodies ask the format's name at run time
(`s.format()`) to pick the effective value, a string compare per field; the attribute values themselves
are comptime constants.

Enums: a variant without fields is its name as a string; one with fields is a record of its fields under
the variant's name (`{"Circle": {"r": 2}}`), or, with `serialization(tag = "kind")`, a record with the tag first
(`{"kind": "Circle", "r": 2}`); positional fields are named by their index. `rename_all` applies to the
variants and, inside them, to the field names. A record reads its members in any order, a missing one is
an error naming the path unless the field is an Option (`missing`), `default` or `skip` (the type's
Default), and an unknown member is an error unless `unknown = "ignore"` for the format.

Escape hatches. (1) the per-format attributes above; (2) a per-field adapter module,
`serialization(with = module)` (C8.63); (3) a hand-written `impl Serialize for T` (or Deserialize) that
branches on `s.format()`. Limits found: a variant's payload fields took no attributes until 0.10.0
(#173: `name`, `with` and `check` now apply to them; `skip`, `default` and `flatten` do not, a
variant is built from all of its fields); there is no reflected type name, so the data model's `begin_record` takes only the
number of fields. Unknown members: a record rejects the ones neither its own nor taken by a flattened
field (C8.63), an enum the ones neither the tag nor a field of the variant.

## C8.63: field adapters, unknown members (#164, #165, #166)

Decisions C818 and C819. Code: compiler/parse.ei (`attr_decl`), compiler/check.ei (`is_module_key`,
`module_value`, `ct_module_call`, `field_skipped`); std/serialization.ei (`which`, `read_one`,
`reject_unknown`, `deserialize_record`, `deserialize_enum`); tests: tests/run/serial_with.ei,
tests/std/serial_unknown.ei, tests/checks/fail/e0822_adapter_not_imported.ei and
e0822_names_module_not_str.ei.

**A key that names a module.** The keys of an `attr` declaration may now carry attributes. One is
built in: `@[names_module]` on a `str` key (anything else is E0822) says its value is the name of a
module the file imports, written as the import names it (`import app.unix_millis`, then `with =
unix_millis`). `check_attr_use` resolves it where the attribute is written (`resolve.alias_pre`; a
name that is no imported module is E0822) and keeps the module's prefix in the attribute's value; the
value of the key in `attr[A](x)` stays a str (the name, empty when not given), so `comptime if
attr[A](f).key != ""` works. The word `module` is a keyword, hence `names_module`.

In a derivation `attr[A](f).key.fn(args)` calls `fn` of that module with `args`
(`ct_module_call`, tried first by `method_call_in`): the module is the one the attribute named,
whichever module the derivation is written in. `E0830` when the key names no module for this field,
E0112 when the module has no such function, E0801 when it is private. In the bounds pass (a type
parameter) the call is checked in its instances.

**Adapters.** `serialization`, `json` and `toml` have `@[names_module] with`. The adapter module has
`pub fn serialize[S: Serializer](v: T, inout s: S) -> Result[(), Error]` and
`pub fn deserialize[D: Deserializer](d: D) -> Result[T, Error]` for the field's type T. The
derived bodies pick the module for the format being read or written (`serialization.which`: the format's
own `with`, else `serialization`'s, else the type's own implementation), so `@[json(with = as_text)]`
changes only JSON. A field with `serialization(with = m)` does not need Serialize or Deserialize for its
type, and the tree check (E0833) leaves it out. A member that is absent is an error naming it
(`missing field`) unless the field is `default` (which needs the type's Default): an adapter is not
asked about an absent member, so an `Option` field with an adapter needs `default`.

**Unknown members.** A derived record reads its fields and then rejects any member that is neither
its own nor taken by a flattened field. `Deserialize.deserialize_flat(d, inout known)` is how a
flattened type adds the member names it takes (its own flattened fields' too), so the outer
record knows the union (#165). A derived enum rejects, in a variant's body, the members that are
neither its fields nor the tag (#166). `unknown = "ignore"` allows them and is a key of `serialization` as
well as of `json` and `toml`. The check happens after the fields are read, so a missing or ill-typed
field is reported before an unknown member. A hand-written type that can be flattened defines
`deserialize_flat` with the new parameter and pushes the names it reads.

## C8.64: validation, `@[check(...)]` (#101)

Decision C820. Code: std/serialization.ei (`attr check`, `Checkable`, `Counted`, `check_size`,
`deserialize_record`, `Error.more`, `errors`, `messages`, `combine`); std/validate.ei; tests:
tests/run/serial_check.ei, tests/std/validate.ei; eider-openapi derive.ei (`refine`) and
tests/derive_test.ei.

```eider
@[derive(Serialize, Deserialize)]
type Product = {
    @[check(min_len = 3, max_len = 12)] sku: String,
    @[check(min = 0, max = 1_000_000)] price_cents: i64,
    @[check(format = "email")] contact: Option[String],
    @[check(one_of = "new,used")] condition: String,
    @[check(min_len = 1, max_len = 10)] tags: List[String],
}
```

The keys are small and compose: `min`, `max` (value range of a number, inclusive; through `Option`,
and for each element of a `List` or `Map`), `min_len`, `max_len` (size of the field itself: the
characters of a String, the items of a List, the entries of a Map), `format` (a named validator in
`std/validate`: `email`, `uuid`, `uri`, `date`, `date-time`, `ipv4`, `hostname`; plain functions,
no patterns), `one_of` (the allowed strings, comma separated) and `by` (a module with `pub fn
validate(v: T) -> Result[(), String]`, run on the field's value; a custom rule, which schemas do not
describe). A key that is left alone is not checked. Attribute keys are integers, bool and str, so
float bounds are not expressible yet; a `min` on a `f64` field compares with the integer.

**When.** The derived `deserialize` of a record, after the record is read, runs the rules of its
fields in field order and reports every violation together, each with the path of its field in the
document (`lines[2].qty: must be at least 1`). `serialization.Error` is `{path, msg, more}`: the first
violation and the others in `more` (`serialization.errors(e)` and `messages(e)` list them, `error_text`
prints one line each). A list or map reads all its elements and reports the failures of all of
them. A violation inside a nested record is that record's error: the parent's remaining fields
are not judged (the parent is not built), so fix those first and read again. That is what a read
gives unless the code that reads asks for everything (#170, 0.10.3): through
`serialization.all_errors(d)`, a reader that wraps any format's reader `d` (`from_value_all(v)` for a
`Value`), a field that can't be read (a nested record with violations, a value of the wrong kind,
a missing member) does not hide its siblings. The record is not built; `record_errors` reads each
plain field again by itself, judges the ones that read and reports everything together, in field
order, at every level of nesting (tests/run/serial_siblings.ei). A record that reads is not read
twice; fields with a `with` adapter or `flatten` are not read again. It is the reader that says
so, not the type or the format: `AllErrors[D]` carries a private attribute that
`deserialize_record` asks with `comptime if attr[reading](D).all_errors`, so the code of a read
through any other reader is what it was, and the errors a program gets from one (and its recorded
test output) do not change in a patch release. The `Deserializer` trait is unchanged, so a format
library needs no new version to be read this way. A key that does not fit
the field (`min` on a `String`, `format` on a number) and an unknown `format` are violations too, so
the first read of the type shows the mistake. Writing is not checked.

**Schemas agree.** eider-openapi's `Schematic` applies the same keys to a field's schema:
`minimum`/`maximum`, `minLength`/`maxLength` (strings) and `minItems`/`maxItems` (lists), `format`
and `enum`, with the value rules going to the elements of arrays and maps; the schema validator
checks the formats that `std/validate` knows, with the same words the decoder uses. A typed handler's
400 has one field error per violation.

## C8.65: tests name their file; lint takes libraries (#162, #163)

Decisions C845, C846. Code: check.ei (the tests loop of `check_all` sets `err_mod` to the
module of the test), main.ei (`module_ok`). Tests: compiler/tests/check/fail/e0401_module_test_names_its_file.ei
and e0110_mod_test_local_named_like_fn.ei (a test block of an imported module: the diagnostic names that module's
file), compiler/tests/pkgs/app/test_error_test.ei (`eiderc test` of a file with no `main`: the error is
reported at the line of the test file, not at the first imported module), compiler/tests/pkgs/lints/libmod.ei
(`eiderc lint` of a module with no `main`).

**Errors in tests.** The checker reports an error in the file of `err_mod`, the module of the item
being checked. Function bodies and signatures set it; test blocks did not ("left as it was, as the
recorded expectations have it"), so an error in a test of a file with no `main` was reported against
whatever module the previous item belonged to (a std module), with the line and column of the real
error. A test block now sets `err_mod` to its module first.

**Lint and `main`.** The checker's E0112 "no `main` function" at 1:1 is dropped by the driver for
`check`, `test` and now `lint`, unless `--lib`/`--wasm` is given. `eiderc lint` with no file lints the
entry module of the package in the current directory (`<name>.ei` unless `eider.toml` says otherwise);
a package that is a library therefore lints like an application.

## C8.66: type arguments at a call, and a binding's type through `?` (#149)

Decision C847. Code: parse.ei (`type_args_ahead`, the type-argument branch of `postfix`; `ECall`
slots e/f hold the type nodes, ast.ei), dump.ei (`targ` children), check.ei (`call_decl`: the
explicit arguments are resolved in the caller's module and bound before inference; `try_op` sets
`C.try_exp`/`try_line`/`try_col`, which `call_decl` consumes for the call at that position).
Tests: tests/run/type_args.ei, tests/checks/fail/e0405_type_args_count.ei and
e0409_infer_result_param.ei, tests/checks/pass/pass_type_args.ei, compiler/tests/parse_ok/type_args.ei.

**Syntax.** `postfix` accepts `[type, ...]` after a path when the matching `]` is followed by `(`;
it checks by parsing the types ahead and rewinding (`type_args_ahead`), so `xs[i](3)` is still an
index followed by the old E0001, and `a[b](c)` with a variable `b` is read as a call with a type
argument named `b` (E0111 unknown type). Type arguments are the first `n` type parameters of the
function (the `uses E` capability parameters do not count); more than it has is E0405.

**Through `?`.** `let n: T = f(x)?` hands `T` to the operand call as `try_exp`. If the callee's return
type is written `Result[A, B]` or `Option[A]`, `A` is unified with it before the call's own expected
type is. The error type is not bound (it converts through `From`), and a callee returning an alias
or another generic wrapper gets no hint. It is a hint only: a failed unification is dropped, as for
the expected type.

E0409's help for a call now says both ways: annotate the binding, or write the type argument.

## C8.67: arguments that are calls, before an `inout` access (#145)

Decision C848. Code: check.ei (`evaluated_first`, used by the read-versus-`inout` loop of
`call_decl`). Test: tests/run/inout_two_phase.ei. An `inout` receiver or argument is passed as a
place and the arguments before the call are evaluated into temporaries, so an argument that is a
call (or `?`/`as` of one) has finished, with a new owned value, when the access begins: nothing
it read is held. E0301 stays for an argument that is a place (a variable, field, element: it may
carry a reference), an operator and a value form (`if`, `match`, block), as in the existing
tests (compiler/tests/check/fail/e0301_*).

## C8.68: a larger stack for `main` (#153)

Decision C849. Code: core/eider_rt.c (`thread_start_sized`, `ei_main`), core/eider_rt.h
(`EI_MAIN_STACK`). Test: tests/run/long_method_chain.ei (two chains of 300 calls). A method chain
is a left-nested tree, and `method_call_in` (262 KiB of frame in the optimized build) and its
callees recurse once per call, so the 8 MiB of a runtime thread held about twenty calls. The
frames are big because the LLVM backend emits no lifetime markers, so every local of a function
has its own slot; shrinking them is the backend's (#129), and until then the stack of `main` is
512 MiB of address space (`MAP_NORESERVE`, touched pages only; `EIDER_MAIN_STACK` changes it). The
compiler is one program, so this is its fix too: a chain of a thousand calls checks. A program that
recurses forever now touches up to 512 MiB before `stack overflow` is reported.

## C8.69: arms inform each other (#143)

Decision C850. Code: check.ei (`sibling_exp`, `compile_if`, `match_arms`, the cast scan in
`compile_match`). Test: tests/run/arm_inference.ei. An arm is checked once and its IR is emitted as it
is checked, so the expectation of an arm can only come from what is already known. With no expected
type (`exp` is NONE) and a value that is bound (not `D_DISCARD`), the type of the arms before
(`match_arms`' `result`; the `then` branch for an `if`) becomes the expectation of the next one
unless it is `()` or `!`; and `compile_match` first scans the arms for a body `x as T` with T an
integer or float and uses it as the starting expectation, which makes `0` above `n as i64` an i64.
Not done here (see "C8.84"): an arm that needs a type (E0409) above the arm that has it, other than by a cast; the
expectation is a hint, so a sibling of another type is still E0401 at the `unify` of the arms.

## C8.70: `panic` with a computed message (#47)

Decision C851. Code: check.ei (`panic` builtin: the argument is checked with no expectation and
may be `str` or `String`; `S_PANIC`'s `ty` is the message's type), llvm.ei (`S_PANIC` loads the
String's text pointer as `print` does). Test: compiler/tests/run/panic_string.ei (stdout flushed,
then `eider: runtime error: bad value 7 (...)`, exit 101). std/testing's assertions use it.
The comptime interpreter reads the message bytes of either type (`S_PANIC`).

## C8.71: `let PATTERN = e else { ... }` (#106)

Decision C852. Code: parse.ei (`stmt`: `at_let_pattern`, the `else` of an `SLetPat`; `fold_let_else`,
called by `block`), ast.ei (`SLetPat` g = else block + 1; `EMatch` g = 1), check.ei (`arm_body`: E0120;
`compile_match`'s unreachable-arm error: E0102 with its own text). Tests: tests/run/let_else.ei,
tests/checks/{fail/e0120_let_else_falls_through,fail/e0102_let_else_irrefutable,fail/e0001_let_else_mut,pass/pass_let_else}.ei,
compiler/tests/parse_ok/let_else.ei. The form is parsed, like `if let`, into a `match`: `block` collects
its statements, and every `SLetPat` that has an else block takes the statements after it as the body of
the first arm, so the pattern's bindings scope over them and a chain of `let ... else` nests to the
right. The match is the block's last statement, so a trailing expression is the block's value. Its
second arm is `_ => { ELSE }`, and `EMatch` g=1 tells the checker that arm must have type `!`
(E0120 otherwise; a poisoned type is not judged). A pattern that matches everything leaves that `_` arm
unreachable, which is the existing E0102, worded for the `else`. The statement starts a pattern, not a
name, when `let` is followed by `(`, or by a name and then `(`, `{` or `.` (`at_let_pattern`); `mut` goes
on the bindings, `let mut Some(x) = ..` is E0001 (what would it make mutable?). The `else` must be on
the line of the expression. Without `else` a pattern after `let` is checked as before (tuples only; E0101
for a refutable one, whose help now mentions `let ... else`). The bindings are those of a `match`
(references into a place scrutinee, as in "References"). tree-sitter-eider: `let_declaration` takes a
`variant_pattern` or `record_pattern` and an optional `alternative` block, and `if_expression` is
`prec.right` so that `let P = if c { a } else { b } else { r }` gives the first `else` to the `if`.

## C8.72: `if`, `match` and blocks as call arguments (#48)

Decision C853. Code: check.ei (`allow_value_args`, `value_arg`, `snap_read`, `value_arg_after`; `C.vf_args`;
`evaluated_first`). Tests: tests/run/value_args.ei, tests/checks/pass/pass_value_args.ei,
tests/checks/fail/e0401_value_arg_unit.ei. `call` and `method_call` put the arguments that are an
`EIf`, `EMatch`, `EBlock` or `EUnsafe` into `vf_args` before they check anything; `expr` takes the
value-form case of its fallback arm (the former E0103) for exactly those nodes, so a value form
anywhere else (an operand, a record literal's field) is E0103 as before. `value_arg` makes a
temporary of no type yet, `compile_value`s the form into it (`Dest(D_VAR, ..)`, as `let x = if ...`
does) and sets the temporary's type to the type of the arms (E0401 for `()` and for `!`), then
`mk_fresh`es it: an owned result is a registered temporary that the call takes like the result of
a call. Evaluation order is the written order. A statement inside the form may assign a variable an
earlier argument read, and the IR reads a variable into a temporary that is only a borrowed copy, so
when a later argument of a function or constructor call is a value form (`value_arg_after`) every
earlier argument that is a variable or place read is snapshotted (`snap_read`: a copy, or a clone of
an owned value, registered for drop). Builtins (`xs.push(..)`, `print`) take no snapshots, and a
method call's receiver is not snapshotted either. Because the temporary holds an owned value, no
reference to a place, `evaluated_first` holds for a value form: `xs.push(if xs.len() > 3 { 1 } else { 2 })`
does not conflict with the `inout` receiver.

## C8.73: List literals, `List[a, b, c]` (#49)

Decision C854. Code: parse.ei (the identifier branch of `primary`; `list_elems`), ast.ei (`EArray` e=1),
dump.ei (`list` flag), check.ei (`array_lit` hands e=1 to `list_lit`). Tests: tests/run/list_literal.ei,
tests/checks/pass/pass_list_literal.ei, tests/checks/fail/{e0409_empty_list_literal,e0401_list_literal_mixed}.ei,
compiler/tests/parse_ok/list_literal.ei. **Design.** A List literal is `List[` elements `]`, with the
type's own name, because `List` is a type and never a value: in an expression `List` is followed by `.`
(`List.new()`, `List.filled`) or, now, by `[`; the parser takes `List` immediately followed by `[` as the
literal (a local variable called `List` would no longer be indexable, and none exists), and the type
`List[i32]` is only parsed where a type is expected. Alternatives: `[a, b]` typed by the expectation (the
fixed array and the List would then be one syntax whose type depends on context, and `let xs = [1, 2]`
would still be an array), a macro-like `list![..]` (a second kind of call syntax), `[..].to_list()` (needs
an array method and a temporary array). `List[]` is the empty list and needs its type from context
(E0409, like `List.new()`). **Semantics.** The elements are evaluated in order, as the elements of an array
literal are, then a new List (`B_LIST_NEW`) takes each by `B_LIST_PUSH`, as `map` builds its result: the
IR and every backend are unchanged, and there is no copy of an array. The element type is the expected
List's (so `let xs: List[u8] = List[1, 2]` and `List[Some(1), None]` check), else the first element's; a
later element of another type is E0401 at that element. An element may be an `if`/`match`/block ("C8.72";
`list_lit` allows them and snapshots earlier variable reads as a call does). The syntax tree is the
`EArray` node with e=1, so every walker (resolve, ide, the closure-capture walk) already covers it.
tree-sitter-eider has a `list_expression` whose first token is `List[` (one token: `List.new()` and the
type `List[i32]` stay identifiers).

## C8.74: checked integer arithmetic (#144)

Decision C855. No compiler change: std/checked.ei adds inherent methods to the integer types
(`impl i32 { fn checked_add(self, other: i32) -> Option[i32] ... }`, as std/math does for `f64`), written
with the wrapping operators and comparisons (the overflow of `a +% b` is seen from the result: `r < a`
for unsigned, the sign of `b` against the order of `r` and `a` for signed; a product by
`r / b != a`, with `MIN * -1` and `-1 * MIN` taken first because `MIN / -1` traps). The file is
generated from one template per kind (signed: `i32`, `i64`; unsigned: `u8`, `u32`, `u64`, `usize`), so
the six impls are textually the same. Methods are visible once the module is imported
(`import std.checked`). Test: tests/std/checked.ei (every `u8` pair against `i32` arithmetic; `i32` and
`u32` edge sets against `i64` and `u64`; `i64` and `u64` edges against the explicit bounds tests the
methods replace).

## C8.75: `eiderc fmt --write` and multi-line strings (#150)

Decision C856. `compiler/fmtcmd.ei` is the command line: `run(path, write, check)` lists the `.ei` files
(`fs.walk` of a directory minus `target`, `.git`, `.vendor`, `node_modules`; a file is itself), formats each
with `fmt.format` and prints the text (a single file, no flag), writes it when it differs (`--write`, one
`formatted <path>` line each) or lists it (`--check`, exit 1). `main.ei` only parses the two flags (Args
`write`, `check`; usage error with any other command) and hands over before it reads the file. The `"""`
refusal in `fmt.pass` is gone: the lexer returns the whole string (opening line, text, closing line) as one
token, `pass` copies a token's bytes and never looks inside, and the shape check compares token text, so the
string's lines and the indentation its closing delimiter removes stay as written, while the line the string
starts on is indented like any other. tests/fmt/run.sh now formats every file of the repository that lexes
(it refused 6 with `"""` before) and tests `--check`/`--write` on a directory (a multi-line string, CRLF, a clean
file left untouched, `target/` skipped, a file that does not lex making the exit code 1).
eider-analyzer's `textDocument/formatting` (`lsp_features.formatting`, through `lsp_analysis.format`) returns the
formatted buffer as one edit over the whole text, `[]` when nothing changes and `null` for a buffer that does
not lex.

## C8.76: `eiderc expand` as source, and who asked (#159)

Decision C857. Code: compiler/expsrc.ei (new), check.ei (`Inst.rm/rpos/rq`, `Reflect.cur`, `request_pos`,
`requested_by`, `check_fn`), lint.ei (`Refl.req`), main.ei (`run_expand`, `--ir`), ide.ei (`Expansion.text`).

**Source.** `expsrc.dump` reads the IR of a function back as Eider. Two passes over the statements: the first
counts the reads and definitions of each local, the second prints. A temporary with one definition and one read is
not printed where it is defined: it waits (`Pend`) with its text and is substituted where it is read, in
parentheses when it is an operator expression used as an operand; a temporary with several reads is a `let tN`
line, one assigned in several places is declared `let mut tN: T` first. Calls keep their written order: a
waiting call that a statement does not read is printed first as a `let`, and a call it does read that is older
than one it leaves behind is printed that way too (`settle`). A local that is written after its definition is
`let mut`. Field names come from the record type (`self.x`), a call whose callee's first parameter is `self` is
`recv.method(args)`, builtins are methods of their first argument (`out.push_str(..)`) or constructors
(`List.new()`). Operations the source does not spell (`S_DROP`, `S_NOTE`, `S_CHECK`, `S_ADDR`) are skipped, `clone`
and `move` print their operand. The wrapper the checker emits for an unrolled iteration (`loop { .. } step { break }`
with no jump inside) is a block under `// iteration of an unrolled `comptime for``; other loops print as
`loop { .. } step { .. }`. The result is for reading (variants print as `<variant n>`, a float literal as its bits);
`eiderc expand --ir` and `eiderc ir` print the IR itself. Tests: compiler/tests/pkgs/lints/expand_src.ei (the derive
test's `Enc` over records, an enum, a generic type, a skipped field), expand.ei (two types), expand_ir.ei (`--ir`).

**Who asked.** `instantiate` stores, when it first creates an instance, the module and position of the innermost
entry of the checker's write-position stack (`at_pos`, pushed by every call, method call and assignment: the
protection rule's) and `c.rx.cur`, the instance whose body is being checked (`check_fn`; NONE in a test). When a
reflective specialization is recorded (`check_fn`), `requested_by` renders `requested by the call at f.ei:L:C`,
and for a requester that is itself reflective ` (in `Pair.enc`), requested by the call at ..` up to eight levels;
that text is the end of the diagnostic's help and the comment above the function in `expand`. An instance
requested outside any call (an operator's trait, a `?` conversion) has no clause. The position is the call
node's (the method name for a method call), not the start of the statement.

## C8.77: `eiderc test --coverage` (#158)

Decision C858. Code: compiler/cover.ei (new), main.ei (`--coverage`, `--lcov`, `--coverage-data`, `finish_coverage`),
driver.ei (`run_llvm_ran`: `run_llvm` that returns, and reads the counts file), pkgtest.ei (a package run), core/
eider_rt.{h,c} (`ei_cov_hit`). Tests: compiler/tests/cover/ (threads.ei, pkg/), scripts/test-compiler.sh "coverage".

`cover.instrument` runs on the IR after checking, before `lower.P` is built from it. It declares `ei_cov_hit` as an
extern function (`ir.add_extern`) and, in every function that is not a `test` block and whose module is one of the entry
file's package (`mods[m].pkg == mods[0].pkg`, not the prelude; `Fn.file` is the module index), rebuilds each block
(`Ir.blocks` is a start and a length into `extra`, so the new run is appended and the block repointed; a block shared
by two statements is done once) with a probe call before each segment that has a statement with a line. A segment is
the statements of a block up to and including an `if` or a loop, or the rest of the block after one; the `if`'s and
loop's own blocks are walked recursively. The probe's operand is a `u32` literal, its id the index into the plan's
probe list (at most `MAX_PROBES`, `EI_COV_MAX` in the runtime). Nothing else in the compiler changes: the call is an
ordinary S_CALL of an extern, lowered by llvm.ei as any other, and the counters live in the runtime, so the units of
llvm_units.ei share them and no module-level global is needed. `ei_cov_hit` allocates its table on first use
(`pthread_once`), adds with a relaxed `atomic_fetch_add`, and registers an `atexit` that writes the nonzero counters
to `$EIDER_COVERAGE` (`run_llvm_ran` sets it to a file in the work directory and reads it after the run; a run that
is killed leaves no counts). `cover.data` maps ids to `path<TAB>line<TAB>count` for every line a probe covers (zero
for the ones no test ran; paths normalized, a line in several probes or instances summed), `cover.merge` sums several
such texts (a package run: `pkgtest.run` gives each file's `eiderc test` a `--coverage-data` file in a work directory),
`report` prints the table (`ran/lines`, tenths of a percent rounded down, the lines not run as ranges) and `lcov` the
tracefile (absolute `SF:` paths).

Precision: a line counts when its segment started. A trap, `return` or `?` in the middle of a segment leaves the
rest of it counted; the `?` and `match` arms are `if`s, so they split segments, and calls that panic are the case
left. Generic functions are counted per instance (a line is run if any instance ran it); code nothing instantiates has
no IR and is not listed. `--coverage` with `--profile` is a usage error.

Functions and the gate (#30). Code: cover.ei (`Func`, `owner`, `shown_name`, `report_fns`, `parse_min`,
`total_tenths`; `output` returns whether the total reached the minimum), ir.ei (`Fn.line`, `Fn.parent`), check.ei
(`check_fn_body` sets the line), main.ei (`--coverage-functions`, `--coverage-min`), pkgtest.ei. Tests:
compiler/tests/cover/fns.ei, pkg-fns.out, scripts/test-compiler.sh "coverage".

An IR function now carries the line of its declaration (`Fn.line`, set when its body is checked; 0 for a closure
and for a function the compiler made) and, for a closure, the function it was written in (`Fn.parent`, set by
`ir.begin_nested`). Neither is printed by `eiderc ir` or read by the backend. `instrument` gives every probe the plan
function (`Plan.fns`) of its IR function's owner, the first enclosing function that is not a closure, so a closure's
lines are its owner's; the owner being a `test` block, the probe has no function (the lines still count in the file,
as before). The probe of the first segment of the owner's own body is its entry: its count is the number of calls
(a body whose first segment has no line takes the highest count of its probes). `data` adds one record per plan
function after the lines, `path<TAB>fn<TAB>line<TAB>calls<TAB>name<TAB>line,line,...`: six fields where a line
record has three, so the two are told apart by shape and the format of `--coverage-data` only grew. The name is
`shown_name`: the IR name without type arguments and without its module, so the instances of a generic function
have one name, and `merge` joins records with the same path, line and name (calls summed, lines joined; the lines
run are looked up in the merged line counts, so a package's files agree). `report_fns` is the table of
`--coverage-functions`, printed before the per-file table, whose text is unchanged. `lcov` writes `FN`, `FNDA`,
`FNF` and `FNH` before the `DA` records of a file, with `@<line>` on a name that is not unique in the file.

`--coverage-min PERCENT` is parsed to tenths of a percent (`parse_min`: 0 to 100, at most one decimal) and compared
with `total_tenths`, the total as the table prints it (rounded down), so a minimum equal to the printed total
passes. Below it `output` says so on stderr and returns false: `eiderc test <file>` then exits 1 if the tests had
passed (their own exit code otherwise), and a package run returns 1. A file's run under a package run
(`--coverage-data`) is not gated; the gate is on the merged report. A report with no lines is 0.0%.

## C8.78: `run --watch` and `test --watch` (#147)

Decision C859. Code: compiler/watch.ei (new), main.ei (`--watch`, `--no-opt`, `run_watch`), driver.ei (`build_llvm` takes
`release`). Tests: tests/watch/run.sh (a leg of scripts/verify.sh).

`eider run` and `eider test` pass their arguments to `eiderc`, so the watch lives in eiderc and `eider` has nothing to add.
`watch.run_program` loops: read the program's files (`resolve.load_from` on the entry file, whatever failed to load left
out; the modules' paths, their directories, eider.toml and eider.lock) and their modification times (`std/fd.stat_path`),
run `eiderc build --no-opt FILE -o <work dir>/program ...` (a subprocess with the terminal as its output, so errors print
as they do for `build`), start the program with `std/child` (stdio inherited, arguments passed), then poll every 200 ms for
a change (waiting 100 ms more once there is one), for the program ending (reported once) and for SIGINT/SIGTERM
(`std/signal.watch`). A change stops the program (`child.kill` TERM, `try_wait` every 25 ms for three seconds, then
KILL) and starts the cycle over, which reads the file set again. Starting the executable directly is the point: through
`eiderc run` the program is `ec_run`'s child in the same process group, so killing eiderc would orphan it. The new `build
--no-opt` is `build_llvm` with `release` false, the optimization level `run` and `test` use. `watch.run_tests` runs
`eiderc test ARGS` as a subprocess to completion; it compares the modification times from before the run, so a change made
during it runs the tests again at once. With no file the set is every `.ei` file under the directory (skipping `target`, `.git`,
`.vendor`, `node_modules`). Not done: inotify/kqueue (polling is the portable form), a `--watch` for `check` and `build`.

## C8.80: stack probes, and the size of the main stack (#196)

Decisions C870, C871. Code: `probe_attr` in compiler/llvm.ei. Tests: compiler/tests/run/stack_overflow_big_frame.ei
(recursion with a 320 KB frame on `main`, under the plain run, ASan and UBSan; TSan is skipped as for
stack_overflow_main.ei), tests/std/stack_overflow_big.ei (the same on a spawned thread). A thread has a
64 KiB guard below its stack; a function whose frame was larger than that (`method_call_in` has about
260 KiB) could move the stack pointer from above the guard to below it in one step, and its first access
landed in whatever was mapped there: a bare SIGSEGV (exit 139) instead of the trap. Every function the
backend defines (not for wasm32, which has no guard) now has `"probe-stack"="inline-asm"`: LLVM's
prologue for a frame over a page touches each page from the top down, so the first access below the
stack is in the guard, whatever the frame. No cost for a small frame, one store per page for a large
one; the price is that the pages of a big frame count as touched (the 1000-call method chain of
tests/run/long_method_chain.ei now uses about 350 MB of the stack where it touched 205 MB).

Smaller frames (lifetime markers, so locals share slots) are not done: the backend gives every IR local
and temporary its own entry alloca and has no scope information to place `llvm.lifetime.start/end`
on; getting it wrong corrupts a live value, and the probe makes frame size a cost, not a hazard. It is
still the lever for #129.

The 512 MiB main stack stays. Measured with stage 2 on this machine: a program that recurses forever
touches the whole stack before it traps (0.28 s, 526 MB resident); 128 MiB takes 0.07 s and 133 MB,
64 MiB 0.03 s. What needs the size is the compiler itself: a chain of 1000 calls was a clean trap at
256 MiB (and a SIGSEGV at 128 MiB before the probe), 350 MB resident at 512. Lowering the default
would make the compiler reject chains it accepts today, to save memory only a runaway program uses, and
it is reserved address space, not committed memory. `EIDER_MAIN_STACK` lowers it per run (a container
with a small memory limit can set it). Revisit when frames shrink (#129).

## C8.81: named arguments and default arguments (#110)

Decision C872. Code: `args` and `fn_decl` in compiler/parse.ei; `arrange`, `check_param_defaults`, `named_mark`,
`note_unnamed` and `call_decl` in compiler/check.ei; `default_text` in compiler/doc.ei. Tests:
tests/run/named_args.ei and named_args_mod.ei (with tests/run/mods/options.ei), tests/checks/{fail,pass}
(`e0121_*`, `e0122_*`, `e0405_missing_argument`, `e0401_default_type`, `pass_named_args`),
compiler/tests/parse_ok/named_args.ei, compiler/tests/doc/shapes (`open`).

Syntax. A call argument `name = value` is an `EArg` with d = the name's symbol + 1 (an assignment is a statement,
so `IDENT =` could not start an expression and nothing parses differently); a parameter `name: T = e` is a
`Param` with d = the default's expression + 1. The tree of a program that uses neither is unchanged.

Arrangement. `call_decl` (every call of a function or method declared with `fn` ends there) calls
`arrange`, which maps the written arguments to the parameters: positional ones fill the parameters from
the first; a named one finds its parameter by name, and must be after the last one filled (named arguments
follow the parameters' order, as in Swift: that keeps evaluation in the order written, which is the order
the arguments are checked and emitted in); a positional argument after a named one, a name that is not a
parameter, a parameter given twice, and a named argument out of order are E0121; a parameter left without
an argument and without a default is E0405 (the old "takes N argument(s)" message when the function has no
defaults and the call names nothing). The rest of `call_decl` runs over the parameters instead of the
written arguments: where `arrange` left a gap the operand is the default's.

Defaults. `check_param_defaults` runs once, after the constants and before any body: for every function
(and the methods of traits, which cannot have one) it checks the rules of E0122, resolves the parameter's
type, checks the default expression against it in the declaring module (so a private `const` of that module
resolves, and no local of a caller can capture the name) with the IR it emits discarded, and requires the
result to be a constant operand (`O_INT`, `O_BOOL`, `O_STR`, `O_FLOAT`). The operand is kept in
`C.argdef`, keyed by (module, Param's default node); a call that leaves the argument out pushes that
operand. Operands of constants are global to the IR, not to a function, so a default can be used from any
body. No expression is evaluated at a call, nothing is copied into the caller's tree, and a default costs
what a literal at the call would.

Not covered, on purpose. Named arguments of constructors, builtins and function values: `call` and
`method_call` mark a call that has named arguments (`C.named_pos`), `call_decl` clears the mark, and a call
that finishes with it set is E0121 (so a new callee path cannot silently ignore a name). A default in the
signature of a trait method and of an impl of a trait is E0122: a call through a bound `T: Trait` would
use the trait's parameters, and the two could differ. Reordering named arguments and a default that
is an expression (`now_ms()`, `List.new()`) are open.

Tools. `eiderc doc` prints `name: T = default`. tree-sitter-eider: `named_argument` and the `default` field
of a `parameter`. eider-analyzer: a definition request on a named argument's name finds the parameter.

## C8.82: 16-bit integers, `u16` and `i16` (#44)

Decision C873. Code: compiler/types.ei (`IK_I16`, `IK_U16`, type ids), and the width tables of check, fold, lower, llvm,
llvm_abi, pats, interp, wasm and consteval. Tests: tests/run/int16.ei, int16_overflow.ei, int16_cast.ei,
int16_ffi.ei; tests/checks/fail/e0501_{u16,i16}_literal, e0401_u16_negate, e0401_u16_i16_mix.

The integer kinds are 0 to 5 as before (`i32 i64 u8 u32 u64 usize`) and `i16`, `u16` are 6 and 7. The type id of an
integer is its kind, so the fixed ids of `bool`, `str`, `()`, `!`, `String`, `f32` and `f64` moved up by two
(`types.BOOL` is 8, `CAPS0` 15), and the names `well_known` lists are in the same order. Everything else is the
same code at another width: literals check against `imin`/`imax`, `as` conversions against `lower.kmin`/`kmax`
(a conversion that doesn't fit traps, as for the other kinds), arithmetic uses LLVM's overflow intrinsics on `i16`,
the wrapping operators and the bitwise operators fold at 16 bits (`fold.wrap`), a pattern's domain is
`Iv(0, 65535)` or the biased i16 range (exhaustiveness of `-32768..=32767`), and the comptime interpreter
cuts values to 16 bits (sign-extending `i16`). A value is widened to 64 bits for printing, formatting and hashing,
as `u8` and `i32` are. At the C boundary `u16` is `zeroext` and `i16` `signext` (clang's x86-64 convention for
narrow integers), a record field is 2 bytes with alignment 2, the header spells `uint16_t` and `int16_t`, and
WebAssembly exports them as numbers.

`std/encoding` returns `u16` from `u16_le`/`u16_be` and takes one in `push_u16_le`/`push_u16_be` (a value that
doesn't fit no longer needs a check), and `std/checked` has `checked_*` for both kinds.


## C8.83: type arguments on method calls (#197)

Decision C876. Code: parse.ei (the `.name` branch of `postfix`: `type_args_ahead`, then the types; `EMethod` slots
e/f as for `ECall`, ast.ei), dump.ei (`targ` children), check.ei (`call_decl`, the `n.f > 0` block now also for
`EMethod`; `method_call_in` for the built-in constructors; `method_call` for the unused case; `C.targs_at`).
Tests: tests/run/method_type_args.ei, tests/checks/fail/e0405_method_type_args_{count,none}.ei and
e0405_builtin_type_args_count.ei, tests/checks/pass/pass_method_type_args.ei,
compiler/tests/parse_ok/method_type_args.ei.

**Syntax.** After the name of a method call, `[` opens type arguments exactly when the matching `]` is followed by
`(` (the rule of "C8.66"); otherwise it is an index of the field. `x.f[T](y)` and `Type.f[T](y)` are the same
`EMethod` node as `x.f(y)` with the types in e/f.

**Which parameters.** `call_decl` binds the written types, resolved in the caller's module, in this order: for
`x.f[...]` (a receiver) the method's own type parameters, since the receiver already fixed the impl's; for
`Type.f[...]` (no receiver) the impl's type parameters first, then the function's own, so `Stack.new[i32]()` of
`impl[T] Stack[T]` fixes `T`, and `Stack.with[str, i64]("k")` fixes `T` then `U`. Capability parameters
(`uses E`) never count. More than there are is E0405; fewer leaves the rest to inference. A trait default method
(`dflt`) has only `Self`, which is never written, so `Type.f[...]` on one takes the function's own parameters only.

**Built-in types.** `List.new[T]()`, `Map.new[K, V]()`, `Chan.new[T]()`, `Mutex.new[T](v)`, `Box.new[T](v)` and the
other built-in statics build the type from the written arguments and check the call as if that type were the
expected type (so they need no annotation, E0409); a wrong count is E0405. Built-in instance methods
(`xs.len[T]()`) and any other callee that takes no type arguments leave `C.targs_at` (the position of the call that
used its arguments) unset, and `method_call` reports E0405 "takes no type arguments" at the method name, instead
of dropping the types silently.

Not done: type arguments of a method called through a trait (`Trait.m[T](x)` reaches `call_decl` with the receiver
moved to the first argument, so it works for the method's own parameters only), and the resolver/IDE do not index
the written types (as for `f[T](x)`).

## C8.84: an arm that needs a type above the arm that has it (#199)

Decision C877. Code: check.ei (`match_arms`, `compile_if`/`finish_if`, `later_arms_type`, `else_branch_type`,
`only_cannot_infer`, `take_diags`). Tests: tests/run/arm_inference_below.ei, tests/checks/fail/e0409_all_arms_none.ei and
e0409_if_both_none.ei, tests/checks/pass/pass_arm_below.ei.

"C8.69" gives an arm the type of the arms above it. When an arm gets none (`exp` is NONE, the value is bound) and
the expression in it needs one, `expr` records E0409 ("cannot infer", a recovery point: the arm's value is the
error type and checking goes on). `match_arms` notices: the arm's body recorded only E0409s (`only_cannot_infer`
from the length of `c.diags` before it). It then checks the arms below with errors muted and the IR thrown away
(`later_arms_type`: `snap`/`restore`, `c.mute`, `c.rec.on` off, as `run_defer` re-emits a deferred statement), which
lets those arms use the same rule among themselves, so any number of `None` arms above one typed arm works. If that
gives a type (not `()`, `!` or an error type), the arm's E0409s are taken out of the record, the arm's code is dropped
(`restore` truncates the pending IR to before the arm) and the arm is checked again with the type as its expected
type; the arms after it get the same type as their `exp`. If no arm below gives a type, the recorded E0409 stays and
the arms are checked as before, so the error, its position and its count are those of "C8.69". `if` is the same
with the `else` branch (`else_branch_type`): the `if` is checked again from its condition with the type as
expectation.

The cost is bounded: the second check happens only for an arm that already failed with E0409, and the arms below
are checked once more per such arm (so n `None` arms above one typed arm check the tail about n times).
A side effect of the first check on the checker's state that is not in `Snap` (a monomorphized instance, a lint hit)
is kept; an instance is shared by its key, so a repeat creates nothing new.

## C8.85: operator arguments of an `inout` call (#198)

Decision C878. Code: check.ei (`evaluated_first`, used by the read-versus-`inout` loop of `call_decl`). Tests:
tests/run/inout_two_phase_ops.ei; tests/checks/fail/e0301_place_arg_receiver.ei, e0301_field_arg_receiver.ei,
e0301_same_type_cast_place.ei; compiler/tests/check/fail/e0301_read_before_inout.ei and e0301_method_style_roots.ei
(both were operator cases and now name a place).

"C8.67" let an argument that is a call (or `?`/`as` of one) read the variable passed `inout`. A binary or unary operator
(`+ - * / % & | ^ << >> == != < <= > >= && || ! ~`, unary `-`) is now the same. The argument for it:

1. `call_decl` lowers the arguments in order, each to an operand; only the `inout` receiver and `inout` arguments are
   passed as places (`ARG_PLACE`), and a place is only used by the call statement itself. So everything an argument
   computes is emitted before the call, i.e. before the `inout` access.
2. An operator's operand is always a statement's result: `binary`, `negate`, `bit_not` and `!` end in `emit_val`
   (`S_BINARY`, `S_UNARY`) or in a constant, and `&&`/`||` in a temporary assigned in an `if`. None returns one of its
   operands (the one place where `expr` does that, `x as T` to the value's own type, is why a cast of a place stays out).
   So the argument is a fresh scalar (integer, float, bool), not a reference to anything the call can modify.
3. What the operator read has been read when it is emitted; the callee gets the value. An operator whose operand is a
   call that takes the same variable `inout` is two sequential accesses, as `f(inout v, g(inout v))` is already.

What is not relaxed, because it is passed as a reference to the place: a variable, field or element (`f(inout p, p.x)`),
an `as` to the value's own type, and two `inout` arguments of one root. The adversarial cases are in the E0301 tests above.
Operators were E0301 in 0.7.0 as a precaution ("C8.67"); no program that compiled changes, and programs that were E0301
now compile, so the two oracle cases that used an operator now use a place.

## C8.86: name resolution with a deadline (#59)

Decision C879. Code: core/eider_core.c (`ec_dns_start`, `ec_dns_job_fd`, `ec_dns_finish`, `ec_dns_cancel`; the hints and
the result records of `ec_dns_lookup` are `dns_hints` and `dns_collect` now), core/os.ei, std/net.ei (`lookup_by`, `resolved`),
core/ABI.md ("Name resolution"). Tests: tests/core/os_test.c (`test_dns_deadline`, also under ASan and TSan),
tests/std/net.ei.

`getaddrinfo` blocks and cannot be interrupted, so a deadline can only stop waiting for it. `ec_dns_start` copies host and
service, starts a detached pthread that runs `getaddrinfo`, and returns a job number (a slot of a 64-entry table).
The job owns a pipe: the thread writes one byte when it is done, so the caller waits for the read end with
`ec_fd_wait`, which parks a task and takes a deadline like any other wait (`fd.wait_ready`). The job's `state` is 0
running, 1 done, 2 abandoned. The thread writes the byte, then moves running to done; if that fails, the job was
abandoned in between and the thread frees it. `ec_dns_finish` collects the records into the caller's `out` on the
caller's thread (the thread-locals of "Thread-locals across a park" are never touched by the resolver thread) and frees
the job; `ec_dns_cancel` moves running to abandoned (the thread frees the job when the resolver returns) or, for a
finished one, frees it. So an abandoned lookup costs a thread until the resolver gives up (the system's resolver
timeout, seconds) and nothing else: no handle to join, which is why a `spawn` and a `Chan` could not do it (the last
`Task` handle joins its thread). At most 64 lookups are pending at once (`-EMFILE`; a program that abandons more than
that in a resolver timeout gets the error, not unbounded threads).

`net.lookup_by(host, service, family, kind, dl)` is `lookup` with `dl`: an error naming the host and "the deadline
passed" at the deadline. Not done: `http/client` accepting a host name (acceptance of #59) belongs to eider-http, which can
call `net.lookup_by` now.

## C8.87: `comptime embed` of bytes (#160, #102)

Decision C904. Code: consteval.ei (`T_BYTES` in `const_kind`, the `binary` flag of `embed_all` and `embed_read`, the
`e = 3` mark in `eval_one`), check.ei (`check_const`, `ident_value`), ir.ei (`B_BYTES_LIT`), llvm.ei and interp.ei (its
lowering and evaluation); tests: tests/run/embed_bytes.ei (data in tests/run/embed/blob.bin),
tests/checks/fail/e0807_embed_bytes_*.ei and e0807_embed_list_i32.ei.

`const X: List[u8] = comptime embed("path")` is the file's bytes, any content. The constant's type picks the form of
the one function: `str` (C8.55) needs valid UTF-8, `List[u8]` takes anything. The initializer must be the `embed` call
itself (E0807 otherwise, at the constant's name: a `List[u8]` has no comptime evaluation); the path rules and their
errors are C8.55's. `eval_one` leaves the call as a literal node holding the bytes (in the module's `strs`, which may
hold NUL and any other byte: they are `List[u8]`) and marks the constant `e = 3`. `check_const` gives such a constant
the type `List[u8]` (exempt from E0504: it owns no heap memory, the value is a table entry) and registers the table
entry as its operand; each use (`ident_value`) is `B_BYTES_LIT` of that operand: a new list of all the bytes of the
entry, made by the same glue as `str.bytes()` but with the entry's length, not `strlen`. So the file is a private
constant in the binary's read-only data (`@.sN`, emitted only when used, `\XX`-escaped in the IR), and a use costs one
allocation and one `memcpy`; the list is the program's own (a change, a `push`, a `move` never touches the constant or
the next use). The comptime interpreter does the same (`B_BYTES_LIT` in interp.ei). The constant is used from any
thread: there is no shared state.

Not done, as proposed in #102 and left for measurement: a static buffer shared with a never-zero count (a use would
cost nothing, but the count is a plain `n++` in inline IR at many sites and the C core, so it needs an immortal
sentinel in each and a thread-safety argument). The embed of a directory is #229. The analyzer edge of C8.55 is still
open.

## C8.88: `comptime embed_dir` and std/embed (#229, #102)

Decision C905. Code: consteval.ei (`embed_dir_pack`, `dir_files`, the `embd` case of `embed_all`), std/embed.ei; tests:
tests/run/embed_dir.ei (the tree in tests/run/embed/site/), tests/checks/fail/e0807_embed_dir_*.ei.

`const WEB: List[u8] = comptime embed_dir("web")` embeds every file under a directory. It is C8.87's constant (a
`List[u8]` whose initializer is the call; E0807 for any other type), and `embed_dir` is `embed`'s directory form: a
string literal relative to the declaring file, the directory inside the package after symlinks (checked before anything is
read, so `..` does not walk the tree), every file read by `embed_read`, so each one is confined too. The files are the
regular files under the directory, recursively; a symbolic link to a file is that file, one to a directory is an error (they
are not followed: no loops), and so is any other kind of file, a missing directory and a directory with no files. They are
packed in byte order of their relative paths (`/` separators) into one archive, so the result does not depend on the order the
file system lists them: `"EMB1"`, a u32 count, then per file a u32 path length, the path, a u64 data length and the data, all
little endian. The call becomes a literal node holding the archive, as in C8.87.

std/embed reads the archive with no capability: `count`, `paths`, `assets` (a `List[Asset]`, `Asset = { path, data }`, both
`List[u8]`) and `get(archive, path) -> Option[List[u8]]`, which copies only the file it finds. Every read is bounds-checked:
a value that is not an archive is an `Err`/`None`, never a trap. Each use of the constant is a copy of the whole archive
(C8.87), so a program takes it once into a `let`.

Why an archive in a `List[u8]` and not a `List[Asset]` constant (as first proposed in #102): a constant of records owns heap
memory (E0504) and an aggregate comptime value is #100; the archive needs neither, and `assets` gives the list. Not done: a
glob form (a directory and a filter in code cover migrations and static sites; revisit if #229's case needs one), and an
analyzer edge from the sources to the embedded files.

## C8.89: file locks, chmod and write modes in std/fs (#243)

Decision C906. Code: core/eider_core.c (`ec_chmod`, `ec_write_file_mode`), core/ABI.md ("Files"), core/os.ei (`chmod`,
`write_file_mode`, `fd_release`), std/fs.ei; tests: tests/std/fs_lock.ei (one process: exclusive and shared, `try_lock`,
`lock_until`, a blocking task, early return and `?`, a directory, a child that must not inherit the lock, chmod and the
modes) and tests/std/fs_lock_procs.ei (four processes adding to one counter, which ends at exactly 200).

`std/fd` already had the primitives (`open` with a mode, `lock(fd, exclusive, wait)`, `unlock`, `chmod(fd, mode)`); the gap
was the path level. `fs.lock(path, exclusive)`, `fs.try_lock` and `fs.lock_until(path, exclusive, dl)` return a `Lock`, a
record whose `Drop` closes its descriptor, which is what releases an `flock`. So it is released at the end of its scope, on an
early `return` and on `?` (the drop runs on every normal exit; a trap runs no drops, but the kernel releases the lock when the
process ends). `Drop` cannot declare capabilities, so the drop calls `os.fd_release`, a core function whose only capability is
`ffi`, which does not leave its package (the way std/profile's `Restore` reaches the core): releasing a handle the program
already holds needs no capability of its own, and `fs.lock` itself needs `fs`. The descriptor is opened by `fd.open`, which is
`O_CLOEXEC`, so a child started with `std/child` does not keep the lock alive (tested). A file that is missing is created
(0644 before the umask), never truncated, and left in place on release; a directory is locked as it is. The lock belongs to the
open file description, so two `lock`s of one path conflict inside one process too. `flock` has no timeout, so `lock_until`
tries with `LOCK_NB` and sleeps 1 ms doubling to 20 ms between tries, checking the deadline after each (it may return a little
late; a passed deadline still tries once); `lock` blocks the OS thread.

`fs.chmod(path, mode)` is `chmod(2)` by path (`ec_chmod`), because `fd.chmod` needs a descriptor and opening one needs read
access, which a mode-0200 file does not give. `fs.write_mode` and `fs.append_mode` are `write` and `append` with
`ec_write_file_mode`: `open(O_CREAT, mode)` creates the file with its mode in one step (never more permissive, even briefly,
which a `write` followed by `chmod` is), an existing file keeps its own mode. A mode above `0o7777` is an error in both, not
masked. `fs.write` and `fs.append` are unchanged (0666 before the umask, as before).

Not done: byte-range locks (`fcntl`), a lock that waits in a task without blocking its thread (use `lock_until`), `fs.touch`.

## C8.90: `child.start_with`, process groups and sessions (#239, #233)

Decision C907. Code: core/eider_core.c (`ec_spawn_ex`, `spawn_env`, `ec_setsid`, `ec_setpgid`, `ec_getpgid`; `ec_spawn` is a
wrapper over `ec_spawn_ex` now), core/ABI.md ("Processes"), core/os.ei, std/child.ei (`Stdio`, `Spawn`, `options`, `start_with`,
`kill_group`, `wait_group`, `setsid`, `set_group`, `group_of`); tests: tests/core/os_test.c (`test_spawn_ex`),
tests/std/child_spawn.ei.

`child.start` could only inherit a stream, send it to /dev/null or to a pipe. `start_with(argv, options)` adds a file (`File`:
read for stdin, created and truncated for stdout and stderr; `Append`), one of our descriptors (`Fd`, a duplicate, still ours), and
`Stdout` for stderr (`2>&1`: the same open file, so the output stays in order); the environment (added to ours, replacing the same
name, or `clear_env` for only the given variables); a working directory; and a new session (`detached`, `setsid`) or process group
(`with_group`, `setpgid(0, 0)`). No shell is involved, so nothing is quoted: `ec_spawn_ex` takes the arguments, the
`NAME=value` entries, the directory and the file paths as NUL-separated strings in the core's input buffer.

Everything that can fail is done before the program runs and reported with the step that failed. The files are opened and the
descriptor checked by the parent, before the fork (close-on-exec, so the child has only 0..2); the directory, session and stream
setup happen in the child with async-signal-safe calls only (the environment array is built in the parent, and the child sets
`environ` before `execvp`). A failure in the child is written to the same close-on-exec pipe that reports a failed `exec`, as
`{stage, errno}`; the parent reaps the child and returns `-errno` with the stage in `out`, which `start_with` turns into
"cannot run X: cannot open stdout file P: ..." or "...cannot change directory to D: ...". Bad options (stdin appended,
`Stdout` anywhere but stderr, a variable without a name or with `=` in it, a NUL byte, an empty path) are refused by
`start_with` before anything runs, and by the core with `-EINVAL`.

The program is searched on the `PATH` of the child's environment (ours unless `clear_env`, then execvp's default path): the
lookup happens after the environment is set. The group helpers: `kill_group(pgid, sig)` is `ec_kill` with `-pgid` (it refuses
`pgid < 2`: `-1` would be every process we may signal), `wait_group(pgid)` is `waitpid(-pgid)` for any child in the group and
returns which pid ended (`Reaped`), `setsid`, `set_group` and `group_of` are the calls of the same name for the caller.

`proc.run_spec` is the other half of #239 (C8.92). Not done: user and group switching, resource limits, a pseudo-terminal.

## C8.91: `fs.stat`, `read_range`, `statvfs` and the allocated size (#212, #233)

Decision C908. Code: core/eider_core.c (`stat_put`, `ec_statvfs`), core/ABI.md ("Files": the stat record is 40 bytes, `ec_statvfs`),
core/os.ei, std/fd.ei (`Stat.allocated`, `CHAR_DEVICE`, `BLOCK_DEVICE`), std/fs.ei (`stat`, `lstat`, `read_range`, `FsStats`,
`statvfs`); tests: tests/core/os_test.c (`test_sparse_and_statvfs`), tests/std/fs_stat.ei.

Most of #212 was already in `std/fd`: `fd.stat_path(path, follow)` returns size, kind, permission bits and mtime, and `fd.read_at`
reads a range. What was added is the path-level API in `std/fs` and the allocated size. The stat record gained a last field,
the bytes allocated on disk (`st_blocks * 512`), so a sparse file (a volume image made with `truncate`) shows `allocated < size`;
`fd.Stat` got `allocated` as its last field, so code that reads fields is unaffected (only std/fd constructs a `Stat`, in this
repository and in the siblings). `fs.stat` follows a final symlink, `fs.lstat` describes it; a missing path is an error.
`fs.read_range(path, offset, max)` opens, reads with `pread` in a loop (a single read gives at most 1 MiB) and closes: up to `max`
bytes, fewer at the end, empty past it; it needs `io` as well as `fs`. `fs.statvfs(path)` is `statvfs(3)`: `FsStats` has the block
size, and total, free and available bytes (blocks times the fragment size) and inodes; `available` is what an unprivileged process can
use, `free` what the superuser can. File systems that report counts with every bit set are clamped to the largest i64, not trapped on.

Not done: access and change times, owner, link count, inode and device numbers (they can be appended to the record the same way),
`utimes` with chosen times.

## C8.92: `proc.run_spec`: stdin, environment, directory (#239)

Decision C909. Code: core/eider_core.c (`run_impl`, `ec_run_ex`; `ec_run` is a wrapper now), core/ABI.md ("Running a program"),
core/os.ei, std/child.ei (`Plan`, `plan`, `describe_failure`), std/proc.ei (`Spec`, `spec`, `run_spec`); tests: tests/core/os_test.c
(`test_run_ex`), tests/std/proc_spec.ei.

`proc.run_with` could not give a program input, an environment or a directory. `proc.run_spec(argv, options, spec)` can:
`proc.spec().with_stdin(bytes).with_env(n, v).clear_env().with_cwd(dir).detached()`. The work is in the core, where the loop
that already drains stdout and stderr under a deadline now also feeds stdin: `ec_run` starts its child with `ec_spawn_ex` (so the
two share every start option, the failure stages and the error text: `child.plan` and `child.describe_failure` are the shared
Eider side), makes the child's stdin pipe non-blocking and polls it for `POLLOUT` beside the two output pipes, closing it when
the bytes are written (at once if there are none). So input and output larger than a pipe do not deadlock (tested with 3 MiB each
way), and the deadline covers the feeding. A child that exits or closes its stdin without reading everything is not an error
(`SIGPIPE` is ignored by the spawn, the write fails with `EPIPE`, the stream is closed, and the exit status is the result). Without
`with_stdin` the child's stdin is ours, as in `run_with`; a timeout still puts the child in its own group. `ec_run`'s behaviour
is unchanged (its own tests pass on the new path). The wire form of `ec_run_ex` is NUL-terminated strings followed by the raw stdin
bytes, because the input may contain NULs.

## C8.93: `unwrap` and `expect` say what the error was (#238)

Decision C910. Code: core/prelude.ei (`Result.unwrap`, `Result.expect`, `Option.expect`), check.ei (the `__unwrap_failed`
intrinsic, `W.unwrap_failed`); tests: tests/run/unwrap_message.ei.

`r.unwrap()` on an `Err` trapped with "called `unwrap` on an Err value" and dropped the error. It now says
`called `unwrap` on an Err value: <e>`, and `r.expect("msg")` (new, also on `Option`) traps with `msg: <e>`. The error is
shown through `Show`, which every `String` error from std and every derived record or enum has. `unwrap` is defined for any `E`
with no bound, so a Result whose error cannot be shown (a function, say) must keep working: the prelude calls
`__unwrap_failed(msg, e)`, a checker intrinsic like `panic`, which per instantiation asks `has_trait(Show)` of the error type and
builds `msg: <e>` (a fresh `String`, `B_SHOW` into it) or, when there is no Show, traps with `msg` alone. The name starts with
`__` so no user function name becomes reserved. Landing it took two steps, because the seed compiler reads the prelude: the
intrinsic first, the seed regenerated, then the prelude.

## C8.94: the test runner: asserts that clean up, `skip`, `--strict`, package runs (#240, #241, #244)

Decision C911. Code: core/eider_rt.c (`ei_test_fail`, `ei_test_skip`, `ei_test_skip_now`, `ei_test`, `ei_tests_done`),
check.ei (`SAssert`, `skip_call`, `W.skip`), ir.ei (`B_TEST_FAIL`, `B_TEST_SKIP`, `B_TEST_SKIP_NOW`), llvm.ei, main.ei
(`--strict`, `eiderc test <dir>`), pkgtest.ei; tests: tests/run/test_soft_fail.ei.

A failed `assert` is a trap, and a trap does not unwind (memory.md), so a test that failed an assertion leaked what it set up,
and the runner went on in the same process. Only for `test` blocks: an `assert` written directly in a test's own body (the
checker knows it is in a test function, not a closure or a helper) is compiled as `if !cond { ei_test_fail(msg); <drops and
defers>; return }`, the same exit path a `return` takes. `ei_test_fail` prints `FAILED` and the message exactly as a trap does and
returns; `ei_test` then counts the test as failed. An assert in a function the test calls is unchanged. `skip(reason)` is the
same shape (`ei_test_skip`, then the return path); from a helper it is `ei_test_skip_now`, which leaves through the trap's
`longjmp` (no defers) and is still reported as skipped, and sets a flag that turns off the leak report, which would otherwise count
the abandoned frames. Outside a test run it traps. A skipped test prints `skipped (reason)` and is counted: `N tests, F failed,
S skipped[, K filtered out]`; with `--strict` or `EIDER_TEST_STRICT` set it is a failure. `skip` is not a reserved word: the call
is the runner's only when the program has no function, variant or local of that name.

#244 was largely there (`eiderc test` with no file runs every file with a `test` block, once, with one summary: pkgtest.ei).
Added: `eiderc test <dir>` for the package in another directory, the skipped count in the aggregate line, `--strict` (and
`--filter`, which existed, is passed through). Two quick improvements to diagnostics of the same issues: E0401 for an array where a
List is expected says the List literal is `List[...]` (#225), and E0001 for a `{...}` that is not an expression says a literal
brace is written `{{` and `}}` (#234, where the escape already existed).

## C8.95: `serialization(skip_none)` (#242)

Decision C912. Code: std/serialization.ei (`skip_none` on `serialization`, `json` and `toml`, `Optional`, `serialize_record`); tests:
tests/std/serial_skip_none.ei.

`@[serialization(skip_none)] initrd: Option[String]` leaves the field out when it is `None` instead of writing a null (json, toml, every
format: `json(skip_none)` and `toml(skip_none)` are per format, as for the other attributes). Which fields are written is needed
before the first one (`begin_record(n)`), so `serialize_record` decides per field in both loops. It asks the value through a new
trait `Optional { fn is_absent }`, implemented for `Option[T]`, and only inside a `comptime if` on the attribute, so a field
without it needs nothing and a `skip_none` on a field that is not an `Option` is a compile error naming the missing trait. Reading
an absent field into an `Option` already gave `None`, so the two directions match.

## C8.96: caller locations: `@[track_caller]` (#72)

Decision C923. Code: compiler/check.ei (`fn_tracks`, `check_attr_use`), compiler/ir.ei (`Fn.track`), compiler/llvm.ei
(`call_fn`, `user_line`, `user_trap`), core/eider_rt.c and core/wasm/eider_rt.c (`ei_caller_set`, `ei_caller_get`); tests:
tests/run/track_caller.ei, tests/std/assert_location.ei, tests/checks/fail/e0822_track_caller_not_fn.ei and
e0821_track_caller_key.ei.

A `panic` or `assert` reports the line it is written on, so `testing.assert_eq(1, 2)` named a line of std/testing.ei. A
function declared `@[track_caller]` reports the line of its call instead. A call of such a function first leaves its own
line (file and line, the trap's encoding) with the runtime (`ei_caller_set`, a thread-local), and the function reads it
(`ei_caller_get`) before anything else, so nothing can run between the two. Its `panic` and `assert` statements then pass
that value to `ei_trap`. A tracked function that calls another passes on the line it was given, so a chain of helpers
reports the outermost call. Only `panic` and `assert` change: an overflow or a bounds trap inside the function still
names its own line, which is where that bug is. A call through a function value leaves no line (the callee is not known),
and the function then reports whichever tracked call came last. A generic function's instances and methods are tracked
like the declaration; a trait's default method is not. The comptime interpreter ignores the attribute. The attribute is
built in like `@[derive]`: on anything but a function it is E0822, with a key E0821. `testing.assert_eq`, `assert_ne` and
`assert_ok` are declared with it.

## C8.97: attribute keys with rules: `@[key(values, on)]` (#172)

`@[check(format = "emial")]` and `@[check(min = 1)]` on a `String` field were reported each time the type was
read, not when the program was checked. The compiler does not know `check` (it is `std/serialization`'s), so the
rule is general, next to `@[names_module]`: `@[key(values = "a, b", on = "number")]` on a key of an `attr`
declaration. `check_attr_decl` reads it (`key_rule`) into `AttrDef.allowed` and `AttrDef.on`; `check_attr_use`
then refuses a value that is none of `values` (E0822 "unknown format `emial`", with the closest value as a fix
when the literal is plain: EStr nodes now carry their end) and a key whose `on` is not the kind of the field
(`field_kind`: read from the type node, `Option`/`Box`/`List` are their element, `Map` its values; an alias, a
type parameter or a qualified name is unknown and passes). `key` on anything but an attribute key is E0822, an
unknown key of `key` E0821. `std/serialization` declares `min`, `max` (`number`), `format` (its seven formats,
`text`) and `one_of` (`text`) so; `min_len` and `max_len` stay unruled. The run-time report remains for what the
static check cannot see (tests/run/serial_check.ei, `Misuse`, through aliases). Tests:
tests/checks/fail/e0822_check_format.ei, e0822_check_on_text.ei, e0822_check_on_number.ei, e0822_key_not_attr_key.ei,
e0821_key_unknown.ei, e0822_key_on_value.ei; tests/std/validate_formats.ei holds the attribute's list to
`validate.names()`.

## C8.98: `pub(pkg)` (#112)

`parse.ei` reads `(pkg)` after `pub` (anything else in the parentheses: E0001 "expected `pkg`"). The AST keeps it
without a new field: a function has the flag `ast.FN_PKG` (and not `FN_PUBLIC`), a type, trait, constant or
attribute has `b = ast.PKG_ONLY` (2; `b == 1` stays "public", so every existing reader sees a `pub(pkg)` item as
not public: `eider-doc` leaves it out, the checker's `public` booleans are false). The six E0801 checks call
`vis` instead of `visible`: a `pub(pkg)` item (`pkg_marked`, read from the declaration's node) is also visible
when the using module's `pkg` is the declaring module's (for `NOPKG`: the same directory). E0801's help then
says the item is `pub(pkg)` (`priv_err`). The formatter works on tokens and needs nothing. Tests:
compiler/tests/pkgs/geo/pkg_ok.ei (inside the package), compiler/tests/pkgs/app/pkg_only.ei (from a dependent:
E0801 for the function, the type and the constant), tests/checks/fail/e0001_pub_level.ei.

## C8.99: Error traces (#108)

`try_op` (check.ei) emits the builtin `B_TRACE_ADD` on the failing branch of a `?` whose operand is a Result (not
an Option), before the return; `construct` emits `B_TRACE_RESET` before the S_VARIANT of a Result's `Err` unless
`c.trace_keep` is above 0. `check_fn` sets `trace_keep` to 1 for a function with a parameter of a Result type, and
`arm_body` raises it for the arms of a match whose scrutinee is a Result (`if let` and `let ... else` are matches).
llvm.ei turns the two builtins into `call void @ei_trace_add(i32 <line>)` (the trap encoding of file and line,
`line_of`) and `call void @ei_trace_reset()`; the comptime interpreter ignores them and `expand` does not print
them. The runtime (core/eider_rt.c; core/wasm/eider_rt.c with one static trace) keeps `ei_trace {n, at[16]}` in
each task and one per thread for code outside a task: `trace_cur` points at the running task's and is swapped in
`switch_in`, as `try_top` is. `ei_main_error`, `ei_main_error_i` and `ei_main_error_u` print the lines after the
`error:` line (`  passed `?` at <file>:<line>`, then `  and N more` past 16) and clear the trace. Nothing else
reads it. Test: compiler/tests/run/main_result_trace.ei (a handled error and a task's error leave nothing; a
conversion in a match arm and a function taking the Result keep the trace).

## C8.100: structured comptime constants (#228)

consteval.ei: `const_kind` answers `T_STRUCT` for every type spelling that is not an integer, bool, str or float
(floats: E0807 as before), and for a `List[u8]` whose initializer is not exactly `embed(...)` (`embeds`). The
evaluator program of such a constant has an empty `main` (the value need not have `Show`); `__ct` is run as
before, and `pack` turns the interpreter's value into bytes: the kind (interp.ei `K_*`), then 8 bytes for an
integer or bool, the length and bytes of text, and for an aggregate, enum value or List its variant, the number of
parts and the parts. A Map, a function value or a heap cell does not pack (E0807). The bytes become a string
literal in the constant's module and the item gets `e = 4`.

check.ei: `check_const` reads the bytes against the resolved type (`ct_fits`: E0807 at the constant's name for a
type the bytes do not fit) and records a `ConstDef` with `built` set and the bytes as its operand. A use
(`ident`) calls `ct_build`, which emits the value from the type: `op_int` / `op_bool` / `op_str`, `B_STR_FROM` for
a String, `S_RECORD` / `S_TUPLE` / `S_ARRAY` / `S_VARIANT` for the parts (`ct_parts` gives their types),
`B_BOX_NEW`, and `B_LIST_NEW` followed by a `B_LIST_PUSH` per element. The result is an ordinary fresh value.
`const_pat` refuses a built constant (E0401). Nothing reaches the backends that they did not already lower, and a
later comptime evaluation interprets the same statements. Tests: compiler/tests/run/comptime_struct.ei,
tests/checks/pass/pass_comptime_values.ei, tests/checks/fail/e0807_comptime_map.ei,
tests/checks/fail/e0401_comptime_value_pattern.ei.

## C8.101: `uses R` and `uses R.m` (#224)

The parser reads `name.method` in the `uses` of a `fn` declaration (Cap `b` = method symbol + 1). `signature`
expands such a name after capabilities and capability parameters: `cap_traits` gives the traits it stands for (the
bounds of the type parameter of that name, impl's first; for `Self` in a default method, the trait that declares
the method), and `impl_caps` the capabilities: for each of those traits and each method (or the named one,
`trait_has` else E0203), the instance a method call on the bound type would run (`dyn_instance`: own impl,
inherited default, derived default) and its declared capabilities; a `dyn` type gives what the trait declares, a
type that is still a parameter nothing, a method with type parameters of its own nothing. So the instance's `capl`
is concrete, the body is checked with it, and a function value of it has it in its type. `call_decl` computes the
same for the callee from the call's substitution. A name that is neither a capability, a capability parameter nor a
bounded type parameter stays E0203 (in an instance, as before: a generic declaration that is never instantiated
has no signature). Tests: compiler/tests/run/uses_impl.ei, compiler/tests/check/fail/e0201_uses_impl.ei,
e0203_uses_method.ei, e0203_uses_unbounded.ei.

`resolve_ty` puts an E0801 that comes from a type node of another module (a signature or field read for a use in
the current one) into that module's file, with a help naming the using module: the position was that node's all
along, shown against the wrong file.

## C8.102: distinct types (#111)

`type N = distinct T` parses as a type alias with `i = 1` (`distinct` is a word only there, before a type name on
the same line). `alias_ty` resolves the base as for an alias, requires an integer or float type and no type
parameters (E0111), and answers `types.distinct_of(base, key)`: a `Ty` of the base's kind and `a` with `b` = a tag,
the index + 1 of the declaration's name key in `Types.dist` (interned in `comps` under kind + 64, so the type id is
stable). Everything that reads the kind and `a` (arithmetic, comparisons, casts, patterns, layout, the backends,
the interpreter) treats it as the base; everything that compares type ids keeps it apart. The places that built a
type id from an integer kind use the expected type instead (integer literals, negated literals, a float literal's
width). `types.show` prints the declaration's name; `head_of` answers that name's key, so the type has its own
method table and impls for the base do not apply (`register_impl` accepts a distinct alias as a target, and
`unify_alias` matches it only against itself). `types.base_of` / `is_distinct` give the plain type. Tests:
compiler/tests/run/distinct.ei, tests/checks/pass/pass_distinct.ei, tests/checks/fail/e0401_distinct_mix.ei,
tests/checks/fail/e0111_distinct_base.ei.

## C8.103: `eiderc migrate` (#120)

main.ei `migrate_all`: for a file, or each `.ei` file under a directory (`fmtcmd.files_of`, the walk `fmt` uses),
the text after `migrate.run_attrs` and then `resolve.migrate_imports`, the two rewrites that leave current code
unchanged. Without a flag the result is printed (one file only); `--write` writes a file that changed and prints
`migrated <path>`; `--check` prints the paths that would change and exits 1 if there are any. `migrate-strings` is
not included: it rewrites every literal with braces, so a second run would escape interpolations. The policy the
command serves is docs/site/tooling/compatibility.md. Test: the usage checks of scripts/test-compiler.sh.

## C8.104: `lint --deps` (#113)

`lint.findings` takes `dep`: the package is a dependency of the one being linted. main.ei `run_lint` appends, after
the entry package's findings, those of every other package of the program in load order (not `core` and `std`). For
a dependency the level is computed in two steps instead of one list of settings: its own `[lints]` over the
defaults, a resulting `deny` lowered to `warn`, then the command line over that; a mistake in its `[lints]` is not
reported. So `allow` written by the dependency's author is respected, its `deny` cannot fail someone else's build, and
`--deny` on the command line can. The hits were already recorded for every module the checker saw; only the report
was limited to the entry package. Test: compiler/tests/pkgs/app/lint_deps.ei (a dropped `Result` in geo/util.ei).

## C8.105: what editors asked the compiler for (#208)

Two things the analyzer could not offer because the compiler did not say them:

- **Every missing arm.** `pats.missing` returns one witness, and the E0101 message still names that one. pats.ei
  `missing_all` returns a witness per unhandled shape: for each constructor of the first column's type, one that
  some row names is specialized and its witnesses kept, one that no row names gives itself with `_` fields for each
  witness of the wildcard rows; a type without a constructor list (integers, strings) gives `_`. It stops after 64.
  The match's E0101 lists them in its help (`also not handled: ...`, at most 12 then `...`), which is where the
  analyzer reads them for the fix that adds all the arms. `let` and `for` patterns keep the single witness.
- **The capabilities a call needs.** check.ei `call_decl` already computes what the callee's `uses` comes to at a
  call (capability parameters bound, `uses R` resolved to the implementations' needs). With the IDE recording on it
  notes that set as a mask (`Rec.caps`); ide.ei gives it as `Analysis.caps`, one `CapAt { span, text }` per called
  name with the union over the instances of a generic body (`io, net`). Calls that need nothing have no entry, and
  the built-in `print` is not a declared function, so it has none. `eiderc ide` prints the entry file's under
  `caps`. Tests: compiler/tests/ide/caps.ei, tests/checks/fail/e0101_all_missing.ei.

## C8.106: generated modules, `import name = comptime expr` (#227)

A comptime result usable at item level: the expression gives the source text of a module (decision C935).

- **Parser.** After `import`, a name followed by `=` is this form: an IConst with `e` = 1 (comptime), `f` = 1 and no
  type, and the name pushed on the parser's aliases so `name.x` parses as a qualified name.
- **consteval.ei.** `eval_all` gives each such constant the type `String` and evaluates it with the others (the
  structured-value path, since a String is a record). `eval_one` then takes the bytes (`text_of`) and calls
  `resolve.add_generated` instead of splicing a literal, and removes the item (`unlist`). While it is pending, what
  names it must stay out of the other evaluators: `mentions` records a use of the import's key for every name
  qualified by it (expressions, types and patterns), and now also covers types and traits, which are left out only
  for naming such a module or a type that was left out for it (uses and definitions of types carry `T_TAG`, apart
  from functions of the same key). After a module is added `mentions` is computed again and the new module's own
  comptime constants join the pending ones. A generator that fails leaves an alias with a prefix in `broken`, so the
  names it qualifies are not reported a second time.
- **resolve.ei `add_generated`.** Lexes and parses the text with the declaring module's aliases seeded
  (`parse.parse_seeded`), refuses imports, and adds a module of the same package: path `<file>#<name>`, prefix
  `<name>__0g<declaring prefix>` (hidden in messages like a package's part), the declaring module's aliases from line
  0, its own names computed, placed before the declaring module in `order`. The declaring module gets the alias from
  the import's position.
- **Diagnostics.** A lex or parse error is E0807 at the import, quoting the generated line. check.ei `in_file` adds
  the quoted line to the help of any diagnostic inside a generated module, since no file holds the text.
  `eiderc expand <file> --generated` prints each module's text under `// <file>#<name>`.

Not done: a generated module visible to other files (re-export it through `pub` items), and imports inside the
text. Tests: compiler/tests/run/comptime_module.ei, tests/checks/fail/e0807_generated_syntax.ei,
e0807_generated_import.ei, e0801_generated_private.ei, e0401_generated_body.ei, e0401_generated_not_text.ei.

## C8.107: argument snapshots only where a write is possible (#8)

An argument that reads a variable holding heap data is read without a count, so when a later argument of the same
call may write that variable the read is made a snapshot first (`snap_read`: a counted copy). The test for "may
write" was the form of the later argument alone: any call, operator, cast or `?`. So `nd(c, at(c, m.c, i))`, the
most common shape in the compiler, took a snapshot of `c`: every buffer in the checker's state became shared, and
the next push to each one copied it whole. Checking was quadratic in the size of the program.

Measured with the profiler (scripts/profile-compiler.sh) on `eiderc check compiler/main.ei`, 2026-12-06, on the
development machine: 16.7 s of CPU, 80% of it in four one-line IR builders, with 270,000 copy-on-write unshares
copying 340 GiB. A program of 3,000 calls copied its IR once per call for scalar arguments and five times for
arguments that own memory.

check.ei `later_may_write` now decides: the later arguments must hold something that can write a caller's variable,
which is an `inout` argument, a method call (the receiver may be `inout self`), an assignment, or an `if`, `match`,
block or closure. A call that only takes values works on its own copies and cannot. It scans the nodes between the
argument and the last argument of the call (the parser adds a node after its parts, so they are contiguous); a tree
laid out otherwise counts as writing. The rule for value forms (`value_arg_after`) is unchanged.

| `eiderc check compiler/main.ei` | before | after |
|---|---|---|
| wall clock | 18.6 s | 0.71 s |
| CPU | 16.7 s | 0.26 s |

Programs built by the compiler get the same change: a function that passes a large value and a computed value in
one call no longer shares and copies it. Test: compiler/tests/run/arg_snapshot.ei (the snapshot where a later
`inout` or method call writes, the same results where none can).

## C8.108: `eiderc interpret` (#117)

`eiderc interpret <file.ei>` checks the program and runs its `main` in interp.ei, the IR interpreter that evaluates
comptime constants. Nothing is compiled to C and no linker runs, so the command works where the compiler itself is a
WebAssembly module with no C compiler beside it: the playground (eider-playground) runs programs this way in the browser.

main.ei `run_interpreted` finds the function named `main` among the lowered functions, runs it with `interp.run`, and
writes what the program printed (`st.out`) to stdout when it ends. A trap is reported on stderr in the runtime's form
(`eider: runtime error: index out of bounds (program:16)`) with exit code 101; a `main` that returns `Err` exits
with 1.

It runs what comptime evaluation runs, and refuses the rest with the interpreter's own message: `print` is the only
effect (no files, network, clock, threads or tasks), floats are not evaluated, a record with its own `Drop` is
refused, and a run stops after 1,000,000,000 IR statements. Output appears when the program ends, not as it runs.
It is a way to try the language, not a second backend: `eiderc run` is the reference for behaviour and speed.

Test: scripts/test-compiler.sh, "interpret", run with `CC` set to a path that does not exist.

## C8.109: range types (#260)

`type N = distinct T range lo..=hi` (decision C941). The parser reads `range` as a word only after a distinct
type's base on the same line; the bounds are integer tokens, kept on the IType node as `h` and `j` ((token + 1) * 2
+ negated). `alias_ty` requires an integer base, bounds that fit it and `lo <= hi` (E0111), and records the range
beside the distinct type's name key (`Types.rng`, parallel to `Types.dist`; `types.range_of`, `is_ranged`). The
type id, kind and layout are the distinct type's, so the backends and the interpreter see an integer. The checker
keeps values in the range at the places an integer of a given type is made:

- a literal or negated literal with the type expected, and `k as R` for a constant: `in_range`, else E0501;
- `x as R` for anything else: E0401, with `R.try_from(x)` in the help;
- `binary`: an operand of a ranged type is retyped to the base type (`arith_ty`), the other may be of either, and a
  literal beside it is checked as the base type; the result is the base type's. Where a ranged type is expected,
  the operands are evaluated with the base type expected and a constant result is range-checked and typed as the
  ranged type (so `const ALT: Port = HTTP + 8000` works and intermediate values are not checked);
- negation and `~` of a ranged value give the base type; a compound assignment to a ranged place is E0401;
- `List[R].sum()` is the base type's; `Default` is lacking unless 0 is in the range (`lacks_default`);
- an `extern "c"` result and an `export` parameter can't be or contain one (`has_ranged`, E0803).

`R.try_from(x)` is `B_RANGE_TRY(x, lo, hi) -> Option[R]` (llvm.ei: two compares by the base type's signedness and
an Option built in place; interp.ei the same on wide values). A distinct type's name is now a type name for
associated calls (`is_type_name`, `static_head_ty`), which also makes `Metres.new()` of an `impl Metres` callable.
A distinct type has its own impl table, so nothing in std makes one from an integer behind the checker's back.
Tests: compiler/tests/run/range_types.ei, compiler/tests/check/fail/*_range_*.ei.

## C8.110: a `str` comptime constant computed as a String (#230)

consteval.ei `eval_one`: when the evaluator of a `str` constant (`fn __ct() -> str { return expr }`) fails to check
with exactly "expected str, found String" at the expression, it is built again with `-> String` (`evaluator`'s
`ret_string`), run, and the String's bytes (`text_of`) are spliced in as the constant's string literal, as a
computed `str` is. A String holds no NUL, so the text is a valid `str`. Nothing changes for a constant whose
expression is a `str`, and any other mismatch is reported as before. The conversion exists only here: the literal
lives in the program image, so the reasons of #218 against a run-time `String` to `str` don't apply. Structured
constants are unchanged (a `str` field is still made from a `str`). Test: compiler/tests/run/comptime_text.ei.

## C8.111: methods as comptime items (#154)

`comptime for m in methods(X)` (parse.ei: `EReflect` with `ast.R_METHODS`), `x.[m](args)` (an `EMethod` whose `g`
is the reflected expression + 1) and attributes before a method of a trait or an impl (`attach` on the method's
IFn). check.ei: a `CtBind` of kind `B_METHOD` names the method's IFn (`xm`, `xn`), the trait's key (`tk`, 0 for a
type's own method, then `fd` is its declaration) and the type it is a method of (`ty`, NONE for a trait named
outright); `B_PARAM` is a parameter after `self` of one, `B_ARG` a parameter of a function type. `ct_items` lists
a trait's methods (`trait_methods`) for a trait name or a `dyn` type, and for any other type the entries of
`c.meths` with the type's head and no trait. Types come through `assoc_ty`, which looks the owner up among the
bindings first: `m.Result` and `p.Type` resolve the signature's type nodes in the declaring module with `Self`
(and, for a generic impl, the impl's parameters unified against the type) substituted (`bind_sig_ty`).

`method_at_call` turns `x.[m](args)` into the call `x.name(args)` on a copy of the node and checks it through
`method_call_w` with the trait wanted, so everything a written call does applies. For
`x.[m](comptime for p in fields(m) { body })` it makes one `EArg` -> `EBlock(body)` pair of nodes per parameter in
the module's AST and records each block in `c.rx.iters`; `expr` and `compile_value` look a node up there and, on
a hit, evaluate it with the parameter's binding pushed (the same block node is checked once per parameter, each
time with another `p` and another expected type). The entries are dropped after the call. Nothing reaches lowering
or the backends: what is emitted is the plain call.

Visibility: while `x.[m](...)` is checked and while `p.Type`/`m.Result` are resolved, `Reflect.open` is the
module that declares the method, and `alias_ty`/`inst_type` let that module's private types through. Without it a
library could not serve a trait whose parameter records are private to the program (eider-rpc's
`service.mount_trait`); a field's type was always readable this way (`f.Type` takes the resolved type). Names
written in the arguments of the reflected call see those types too, which is accepted: only the types of the
method's own module open, and the call passes their values anyway (`compiler/tests/run/reflect_methods_private.ei`).

## C8.112: generators (#259)

`gen fn name[G](params) -> T uses caps { body }` (decision C943). parse.ei `gen_decl` makes three items: the
record type `name__gen[G] = { st: u32 }` (IType `i` = 2); an impl for it of `std.iter.Seq` (through an import of
std/iter under the alias `std.iter`, which nothing written can name) with `type Item = T`, or of the language's
`Iter` when the function has `uses`, whose one method `next(inout self) -> Option[T] uses caps` (ast.FN_GEN) has
the generator's body, preceded by an `SGenParams` that lists the parameters; and the function itself
(ast.FN_GENCTOR), returning the record, its body an `SGenLink` to that `next`. `yield e` is an `SYield`, a
statement only while a generator's body is parsed.

check.ei checks `next` like any body (`gen_next_body`), with `()` as the type to return, the parameters declared
as owned variables (registered in the outermost frame, so every exit drops them) and `c.g.on` set: no pointer
references (`new_ref`) and no by-reference captures are made there, `defer` and `return value` are E0834, and
`yield e` (`yield_stmt`) emits `S_YIELD value [the locals that own a value here]`, the list being the checker's
frames at that point. The function's body is left empty (`gen_ctor_body`), and its `next` is instantiated with
it, so a generator that exists has a checked `next`. Until `gen_finish` the record has only `st`: `owns` says a
generator type owns memory and `lacks` that it has Copy and no other derived trait, whatever its fields will be.

`gen_finish`, after `protect` (so the IR has no notes left), rewrites each `next` (`gen_next`):

1. `gn_block` numbers the yields and notes which statements and blocks contain some; a `return` becomes
   `return None`.
2. `gl_block` is a backward liveness pass over the structured IR (loops to a fixed point): the locals alive after
   each `yield` are what that state keeps. One that owns memory but is not in the `yield`'s list is a value of an
   enclosing expression nobody would own while the generator waits: E0834.
3. The record gets a field per kept local: its type, or `Option` of it for a local that owns memory, so that the
   derived drop and copy of the record are right in every state: `Some` exactly for the values alive there.
4. The new body: read `st`; over (`0xFFFFFFFF`): `return None`. Store "over" (a `return`, the end and a trap
   leave it so). State 0 loads the parameters. Then the old body, with a flag `go` that is false while the call is
   on its way to the `yield` it resumes after: statements without a yield are wrapped in `if go`, one with yields
   is entered when `go` or when the state lies in its range, an `S_IF` takes the branch the state is in, and a
   `yield` is `if go { store the kept locals; st = k; return Some(value) } else if st == k { load them; go = true }`.
   Loading leaves `None` in each Option field, so the record never shares a value with the running body.

`gen_ctor` then builds each generator function: a zeroed record, `st` = 0, `None` in every Option field and a
copy of each parameter in its field. Nothing new reaches lowering, the interpreter or the backends: the result is
ordinary IR over an ordinary record, which is why generators work in `--wasm` builds and at comptime as they are.

`for x in e` takes a `std.iter.Seq` (`for_each`: `seq_key`, `impl_of`, `seq_instance`) as it takes an `Iter`.
doc.ei shows a generator as written and leaves out the record and the impl.

## C8.113: mutable aliases through heap memory are pointers (#157)

Decision C950. A mutable alias (`let mut o = orders[i]`, a `mut x` pattern binding) whose place
goes through a buffer a List, a Box or a record with its own Drop owns is an `L_REF` pointer
like a read-only reference ("C8.54"), no longer a place re-derived, bounds-checked and
un-shared at each use. Not in a generator, as there.

The pointer may be written through, so the buffers on its path must belong to the variable
alone at every write. The invariant: **while the alias is live, every buffer on its path is
unique, except between a statement that may share one and the refresh that follows it.**

- **Binding.** `S_ADDR` with `b = 1` (`addr unique` in the IR dump): the backend runs the
  copy-on-write of the place first (`uniqs`, the same calls a store to the place makes), then
  takes the address. Un-sharing may move the buffers under other pointers into them, so the
  binding is a noted write of kind `W_ALIAS`: the live pointer references that go through a
  buffer of its path (`shares_heap`) are set again after it.
- **Sharing.** A buffer becomes shared only when a value that holds it is cloned, and a clone
  happens in an `S_CLONE` or inside code the statement runs: a call, a closure or dyn call, a
  builtin (not `len`, `is_empty`, `push`, `push_str`, `push_byte`, `byte`), `print`, `[x; n]`,
  a comparison of non-scalars (`retains`). After each such statement, every live pointer alias
  is set again with `b = 1` (`share_note`, kept per statement in `Refs.share`), and with it the
  live read-only pointers that share a buffer with one. When nothing was shared this is a
  reference-count test per buffer on the path. So a loop that only reads and writes fields
  through the alias never tests anything after the binding.
- **Writes through the alias** are noted as writes to the place it names (`write_note`:
  `subst_ref_root`, and `WriteInfo.via` names the alias), so E0308 and E0301 are decided as
  before. They move no buffer on the alias's own path, so only the live pointers whose place
  the alias's is a prefix of (`path_prefix`) are refreshed after one, and never the alias itself.
- **Order.** Where several pointers are set again, the mutable aliases come first (each may
  still un-share a buffer below the common path), then the read-only ones, oldest first in
  each group (`strip_notes`). Among aliases any order is right: the first that goes through a
  shared buffer un-shares it, the others find it unique.
- **Borrows.** A temporary that borrows the variable (`S_READ`) across such a refresh keeps
  pointing at the buffer it read, which the other holder still owns; that is what a write
  through a re-derived alias did before.
- **LLVM.** `S_ADDR` with `b = 1` counts as a write of the place's root local for `scan`.
  Stores, drops, `inout` arguments and mutating builtins on `P_LOCAL(alias)` and the places
  under it need nothing new: `uniqs` stops at the root local, so only the buffers below the
  pointer are tested at each write.
- **Tests.** `tests/run/alias_pointer.ei` (a List shared before the binding and after it by
  `.copy()` and by a callee that keeps a copy, a loop with `continue`, an alias of a List field
  of a record with its own Drop with an alias of its element and a read-only pointer beside it,
  a `mut` pattern binding), run at -O2 under the sanitizers by test-compiler.sh like every run
  test; `tests/bench/alias.ei`.
- **Measured** (this container, x86-64, -O2, median of 3): `tests/bench/alias.ei` 390 ms
  before, 233 ms after; `tests/bench/refs.ei` 82 ms and 81 ms; `eiderc build compiler/main.ei`
  9.1 s and 8.8 s, and the compiler built by itself reproduces its own LLVM IR.

## C8.114: the `escape_copy` and `ref_cycle` lints (#11)

Two lints of `eiderc lint` ("C8.56") for the costs the memory model leaves silent
(docs/design/memory-model.md, "Escaping a scope" and "`Ref[T]`").

**`escape_copy`** (group `perf`, warn). An escape copies a value by sharing its buffers; the
real copy is made by the first write to one of them while both values are alive. The lint
reports that write.

- **Shares.** `take` (check.ei), which clones a borrowed operand that is about to be stored,
  notes a share when the operand was just read from a variable's place without an element step
  (`share_at`: the `S_READ` among the last statements; `N_SHARE`, `Refs.shares`). That covers a
  value pushed or inserted, a constructor argument, a field assignment, an earlier argument
  kept while a later one is evaluated (`snap_read`), and the hidden copy of the List a `for`
  runs over. An explicit `.copy()` is a builtin, not a `take`: asked for, not reported.
- **Writes.** Every write is noted now, in every body (`Refs.any` is always on), where before
  only a body with a reference noted them. In the backward pass of the protection rule
  (`lv_block`) a noted write of a variable the function shares stays in the liveness list as
  `WBASE + its index` until a statement that gives the variable a new value (an assignment to
  the variable, a statement whose destination it is: `kill_root`). The pass's users of the
  list take the references only (`refs_of`).
- **The finding.** At a share, the writes ahead that copy a buffer the copy shares
  (`real_copy`: the write's place extends the shared place through a List element, a field of
  a record with its own Drop or a Box, or resizes, swaps or lends `inout` an owned part) are the
  candidates, and the first in the source is reported (`check_share`), with the line of the
  share. A `for` loop's copy is dropped when the loop ends, so only the writes noted while its
  body was checked count (`ShareInfo.wlo..whi`).
- **Limits.** The copy's lifetime is not tracked otherwise: a value stored in a temporary that
  is dropped before the write is still reported (`@[allow(escape_copy)]`). A share of an
  element (`kept.push(orders[i])`) is not followed.
- **Cost.** Noting every write makes the front end 3% slower on the compiler's own source
  (`emit-llvm compiler/main.ei`: 1.39 s to 1.43 s).
- **Found in the compiler:** 7 places, all of the same kind: `f(c, g(x))` keeps a copy of `c`
  for the rest of the block (`snap_read`: a later argument is a call), and the next write to a
  part of `c` copies it. Removed by "C8.115" (#270).

**`ref_cycle`** (group `correctness`, warn). `lint_ref_cycles`, after the bodies are checked:
for every filled record and enum definition (instances of generic ones included), the first
field from which the type itself is reached again behind at least one `Ref` (`reaches_ref`:
through fields, variant payloads, List, Box, array, Map, tuple, Mutex and Chan elements; a `fn`
type and a `dyn` value are opaque). One finding per type, at the field; the instances of a
generic type share the position, so one is reported.

Tests: compiler/tests/pkgs/lints/escape.ei and cycle.ei.

## C8.115: an argument snapshot only where a later argument can write that variable (#270)

"C8.107" and "C8.109" took the snapshot of an earlier argument (`snap_read`) whenever a later
argument held a method call or an `inout`: either might write the variable the earlier one read.
Most can't. `dyn_rule(c, fi[0].copy())` calls a method on `fi`, and `unify(c, m, inout s2, gs)`
lends `s2`; neither can reach `c`. The copy shared every buffer of `c`, lived to the end of the
block, and the next write to a part of `c` copied that part.

- **The rule** (`later_may_write`, `own_root`, `method_may_write`). The earlier argument's root
  is the variable its place expression starts at (`x`, `x.f`, `x[i]`). A later method call or
  `inout` argument counts as a write only when its receiver or place is rooted at the same
  variable, or at a reference (which may name a part of it). A method on another variable, on a
  call's result or on a type's name writes something else. When the earlier argument has no root
  of its own (it reads through a reference, or isn't a plain place), the old rule stands: any
  method call or `inout` counts. Assignments, closures and value forms (`if`, `match`, blocks)
  in a later argument count as before.
- **The snapshot ends with the call** (`end_snaps`). A snapshot `call_decl` takes of an argument
  or of the receiver is a temporary only that call reads; it is dropped right after the call
  instead of with the block, so a later write to the variable finds its buffers unshared.
- **Measured.** `eiderc lint compiler/main.ei` reports no `escape_copy` (it reported 7; one, in
  consteval.ei, read `p` and lent it in the same call and was rewritten). `eiderc check
  compiler/main.ei` on the development machine: 770 ms to 725 ms.
- Tests: tests/run/arg_snapshot_root.ei (the value each call sees, for a write through the same
  variable, a part of it, another variable and a mutable alias).

## C8.116: the snapshot rule in every expression form; a `dyn` method with `inout self` is a write (#273)

Two soundness bugs found by re-checking docs/design/soundness-argument.md against check.ei (its
CB3 and CB4), and three more of the same family found while fixing them. All were use after free
in accepted programs, and all are older than 0.10.2.

- **CB3: operands outside `call_decl`.** The snapshot rule ("C8.107", "C8.115") lived in
  `call_decl` and `construct`. Every other form that reads an operand (a buffer pointer with no
  count) and then evaluates another handed the read on: `xs.contains(f(inout xs))` with `f`
  emptying `xs` read freed memory. Now:
  - `recv_read` (for `recv_op`) in `heap_method`, `text_method`, `combinator`, `fold_list`,
    `trait_method` and the by-value `dyn_method`: the receiver is a snapshot when an argument can
    write its variable.
  - `before_args` in `eval_args` (the arguments of a builtin among themselves), `dyn_method`,
    `call_value` (the arguments, and the fn value itself when it is read from a variable),
    `fold_list` (the initial value) and `List.filled`.
  - `before_elems` in `tuple_lit`, `list_lit` and `array_lit`. The literal moves the snapshot
    into its value where it would have copied the element, so this costs nothing.
  - `binary0`: the left operand of an operator on an owning type (`==`, `!=`, `<`, ...).
  - `ref_method` and `thread_method` (Ref, Mutex, Chan, Task) order instead: when an argument can
    write the variable that holds the handle, the handle is read after the arguments
    (`handle_first`, `handle_recv`), so `r.set(f(inout r))` sets the Ref that `f` left in `r`.
- **The test** (`expr_writes(c, e, root)`): can evaluating `e` write the variable at scope entry
  `root` (NONE: any variable)? A recursive walk of the syntax, unlike `later_may_write`, which
  scans a range of nodes. An `inout` argument or a method call writes when its place or receiver
  can (`place_may_write`): it is rooted at `root`, or at a reference whose recorded place
  (`RefInfo.place`) is rooted at `root`'s local. A builtin method that only reads its receiver is
  no write (`reads_only`: `len`, `get`, `contains`, `slice`, `keys`, ... of a String, List or Map
  whose type the declarations give, and every builtin method of a Ref, Mutex, Chan or Task). A
  method on a type's or a module's name is none. An `if`, `match`, block, assignment or reflected
  call is one, and so is any kind of node the walk does not list. A closure literal is not: its
  body runs later and cannot write what it captures (E0303).
- **The snapshots end with their expression.** `snap_operand` records each in `C.snaps`; `expr`
  drops those taken while it checked its expression that are still temporaries of their own
  (`end_operand_snaps`), and forgets them when the expression failed.
- **`call_decl` had a hole of its own.** `call_arg_after` asked `later_may_write` only when a
  later argument was itself a call, method call, operator, cast or `?`. A call inside a tuple, a
  List or array literal, an index, a field or an interpolated string (`f(xs[1], (0, g(inout
  xs)))`) was not seen. `wraps_call` adds those forms, when `expr_writes` finds a write in them;
  `recv_args_write` does the same for the receiver.
- **CB4: `S_DYNCALL` with `inout self`.** `dyn_method` read the receiver and passed the value;
  the method then wrote the boxed value in place. The place was not made unique (a copy sharing
  the List's buffer changed too) and the call was no write for the protection rule. Now, for a
  method whose `self` is `inout`, operand `a` is the unit and `extra[b+1]` is the place plus
  `ARG_PLACE`; `emit` hands `S_DYNCALL` to `note_writes`; llvm.ei's statement pre-pass runs the
  bounds checks and `uniqs` for it and `dyn_call` takes the `dyn` from the place. An argument
  that reads the receiver's place is E0301, as for a static method.
- **`S_CALLV` gets the place checks too.** The pre-pass ran them for `S_CALL` only, so
  `g(inout xs[i])` through a fn value had no bounds check and no unsharing.
- **A guard is inside the life of its arm's bindings.** `guard_cond` declares the bindings in a
  scope of its own and `arm_body` declares them again, so a write in the guard fell between two
  lives of the reference and got no E0308; the body read a payload the guard had freed.
  `guard_cond` now notes a use (`N_USE`) of each reference binding after the guard.
- **Cost.** A program with none of these shapes compiles to the same code: the compiler's own
  IR is byte-identical with and without the change (519095 lines), and of 313 other programs
  (tests/run, compiler/tests/run, tests/std, tests/safety/run, examples, packages) 309 are; the
  4 that differ are two with `dyn` `inout self` calls, one with an `inout` array element passed
  through a fn value (the new bounds check) and one reflected call with a `comptime for`
  argument (always a snapshot). `eiderc emit-llvm compiler/main.ei` on the development machine:
  0.84 s before and after (8 runs each, both binaries in one directory).
- **Not done.** The forms were found by reading check.ei, not derived from the grammar. A new
  form that reads a place and then evaluates another operand must call `recv_read`,
  `before_args` or `before_elems`; nothing enforces it.
- Tests: tests/run/operand_snapshot_builtin.ei, operand_snapshot_handles.ei,
  operand_snapshot_calls.ei, operand_snapshot_literals.ei, dyn_inout_self.ei,
  operand_index_after_write.ei, operand_assign_after_write.ei, fn_value_inout_bounds.ei;
  tests/checks/fail/e0308_dyn_inout_self_while_referenced.ei, e0301_dyn_inout_self_and_read.ei,
  e0308_guard_writes_scrutinee.ei, e0308_guard_frees_payload.ei; the same under tests/safety
  (s7_*, s9_*).

## C8.117: the compiler's own hot spots (#8)

Measured in "Compile speed" (2026-12-09); nothing here changes the compiler's output: `emit-llvm`
of the compiler and of the 269 programs of tests/run, compiler/tests/run and tests/std is
byte-identical before and after, and so are the unit texts (a cache filled by the compiler
before takes no new entry from the compiler after, for the compiler and 65 of those programs).
Each with its effect on `compiler/main.ei` in user-mode instructions (minimum of 7 runs):

- **Canonical paths once per program** (resolve.ei `canon_of`, `Program.canons`): `load_imports`
  and `locate_dotted` asked the file system for the canonical path of the imported file and of
  the importer's directory at every `import` statement: 487 `realpath` calls for the compiler,
  each a walk of the path's directories. Now a Map from the path asked to its answer, for the
  life of one `Program`: 59 calls. On a local disk nothing measurable (+0.3% instructions for
  the Map); on a network file system `check` 0.69 s -> 0.52 s. A path's canonical form is taken
  not to change while one program loads (the loader already keeps what it read).
- **The reads of a call's arguments only when the call borrows** (check.ei `call_decl`): the
  conflicts between an `inout` argument and the places the other arguments read (E0301, decision
  C902) were collected for every call, with a `List[Option[Diag]]` of one slot per parameter
  (716 bytes a call on average); a call with no `inout` argument and no `inout self` has no
  root to conflict with, and that is most calls. Now the reads are collected only when `roots`
  is not empty and the pending diagnostics are kept by argument index (`late_at`, `late_d`).
  `check`: 2,005.5 M -> 1,957.0 M instructions (-2.4%), 18.5 MiB fewer bytes allocated.
- **A call's label when a diagnostic needs it** (`lbl`): `call_in` built the text of the
  function's key (`kt`) for every call by name, to pass to `call_decl` for its diagnostics. It
  passes the key now (`lk`), and `call_decl` and `arrange` make the text where they report.
  `check`: 1,966.9 M -> 1,930.1 M (-1.9%).
- **A name's key** (resolve.ei `expr_key`): the module's own items are asked first and the
  locals only for a name that is one of them: one Map lookup instead of two for a local or
  another module's name. `check`: 1,930.7 M -> 1,900.1 M (-1.6%), cycles -3.5%.
- **The cut into units** (llvm_units.ei `Names.first`): a table of names records the first bytes
  its names begin with, and `find_at`, `refs` and `rename` neither hash nor look up a name whose
  first byte no name of the table has. Of the 988 k names in the compiler's IR, 745 k are
  registers looked up among the types and 111 k functions looked up among a unit's constants.
  A no-op `build`: 7,261.0 M -> 6,926.6 M instructions (-4.6%), cycles -5%.

Tried and dropped: reserving the lexer's token List from the source size (no gain: growth is
`realloc`, see "Compile speed"). Not done, with the reason there: an append of a `str` to a
`List[u8]` without a temporary (a language change), shared glue (under 4.6% of the IR), the
incremental front end ("The incremental front end").

## C8.118: the program manifest (#8)

The first step of "The incremental front end": a build of a program that did not change runs
no front end. Code: track.ei (what loading asks the file system), manifest.ei (the format, the
cache entry), main.ei (`manifest_key`, `serve_cached`), driver.ei (`plan_llvm`, `cached_llvm`,
`build_cached`, `run_cached`), resolve.ei and consteval.ei (every file access through
track.ei). Tests: tests/manifest/run.sh. Nothing here changes what a build produces: the IR, the
objects and the linked program are the ones of the full build, found by the same keys.

**What a build is a function of.** Capabilities make this checkable: only a function that says
`uses fs` or `uses io` can read a file or a variable, and of the front end only main.ei,
resolve.ei, consteval.ei, toolchain.ei and driver.ei have such functions (lex, parse, check,
lower, llvm, llvm_units, interp, lock and the rest have none: they compute). So the units'
texts are a function of five things:

| input | where it is read | how the manifest holds it |
|---|---|---|
| this compiler | | key: `version.VERSION` and the SHA-256 of its own binary (`/proc/self/exe`; where that can't be read there is no manifest) |
| the options | main.ei `parse_args` | key: the file as spelled, `test` or not, `--test`, the optimization level (`build`: unless `--no-opt`; `run`, `test`: `--release`), `-g`, `--profile` and what it records, `--sandbox`/`--no-sandbox`, the target (`--target`, else eider.toml's `[build] target`, which `parse_args` reads on every run), `--crypto`, each `-l`. Not `-o`, `-j`, the program's arguments, `--filter`, `--bench`, `--fuzz`, `--strict`: they don't change the program |
| the environment | `toolchain.find` (`EIDER_ROOT`, else the binary's place, else the working directory), `driver.version` (the root's VERSION file, which the IR records), `fs.cwd` (relative paths, debug info), `resolve.eider_home` (`EIDER_HOME`, `HOME`), `driver.llvm_units_on` (`EIDER_LLVM_UNITS`) | key: each one's value as this run finds it |
| the tools' answers | `driver.target_names` and `target_arch` (`clang -dumpmachine`, `EIDER_LLVM_CC`), `driver.llvm_f0x` (`clang --version`, `EIDER_LLVM_FLOAT`) | the `t` line: asked again on a hit, compared |
| the file system | main.ei (the entry file), resolve.ei (`canon_in`, `read_in`, `package_of`, `package_in`, `add_pkg`, `lock_at`, `locate`, `locate_dotted`), consteval.ei (`embed_read`, `embed_dir_pack`, `dir_files`) | the `q` lines: every question with its answer |

The file system is recorded as questions and answers (track.ei), not as a list of files, so
that what was *not* there is recorded the same way as what was: `read` (the length and SHA-256
of the bytes, or that it failed), `exists`, `is_dir`, `kind`, `canonical` (the path it gave),
`list` (the names). For `tests/run/adt.ei`, which imports nothing, that is the file, its
canonical path, `eider.toml` not existing in any directory above it (one probe each), and
the prelude; for the compiler 68 files read, 63 canonical paths and 19 probes. A hit asks every
question again, in the order loading asked, and stops at the first other answer
(`manifest.holds`). The argument that this is enough: loading is deterministic, so with the
same compiler, options, environment and tool answers, and the same answer to its first
question, it asks the same second question; by induction it asks exactly the recorded
questions and builds the same program. A question nobody recorded would break it, which is why
resolve.ei and consteval.ei have no call of std/fs left on a path that leads to a program:
what remains is `read_error`, `floor_notes` and `use_file` (the text of a diagnostic: a build
with one writes no manifest), the `migrate-imports` functions, and overlays (the editor's
buffers: `eiderc ide`; a build with one would mark the record unusable). A path with a tab or
a newline, or one question answered two ways during one build, also marks it unusable.

**What the driver reads is not in the manifest.** `CC`, `EIDER_CFLAGS`, `EIDER_SYSROOT`,
`EIDER_LLVM_LTO`, `EIDER_CRYPTO` and `EIDER_CRYPTO_SAN`, `LIBRARY_PATH`, `CPATH`,
`C_INCLUDE_PATH`, the compilers' `--version`, whether clang links with lld, the C core's
sources and headers, the `-l` libraries' contents, the crypto backend's archive, a sysroot's
`libc.a`: the unit and link keys of "C8.27" cover these, and a hit computes those keys with the
same code as a build (`driver.plan_llvm`, which `compile_llvm` and `cached_llvm` share:
everything `compile_llvm` decided before it had the units). The manifest stands only for the
LLVM units' texts: it holds each unit's key and one hash of what the units were compiled with
(clang's identity and command, `units_cmd`); when the command is the same now, the keys are
the ones `build.unit_key` would give, the C core's two keys are computed from its files, and
`build.linked` looks the program up under the link key of all of them. So the manifest is as
strict as the keys by construction, not by a list that has to be kept in step, and a changed
flag, compiler or library is a miss at the same place as before: the linked program is not in
the cache, and the full build follows. What main.ei derives from the loaded program for the
driver is in the manifest: the `[ffi] libs` of the packages (`l`), whether core/crypto is
loaded (`f`; the backend is then found by `driver.crypto_libs_for`, as a build does), and
whether any library is linked, which decides the sandbox mode (`f`; compared on a hit).

**Format** (manifest.ei; `<cache>/man/<k2>/<key>`, text, fields separated by tabs):

```
eiderc manifest 1
k <its own key>
q <R|E|D|K|C|L> <path> <answer>     in the order asked
t <arch> <f0x> <sys.ARCH> <sys.OS>
u <unit name> <unit key>            in link order
c <hash of the units' compiler identity and command>
l <library>                         a package's [ffi] libs, in order
f <crypto> <any library> <sandbox mode>
end <SHA-256 of every byte above>
```

A file that is not exactly this is no manifest (`decode`): the last line sums the rest, every
line is of a known kind with the right number of fields, `k` is the key it was looked up by (a
manifest copied to another name is refused). It is written like every cache entry: made in the
process's work directory and renamed into place, so a reader sees none or a whole one and
concurrent builds of one program write the same bytes. It is written after the program is
linked into the cache, never for a build that failed.

**A hit** (main.ei `serve_cached`, after `parse_args` and `cross_check`, before the entry file is
read): the key, the manifest, every question, the tools, the libraries, then
`driver.build_cached` (the output's directory, a work directory, `plan_llvm`, the lookup, `cp`
out of the cache) or `run_cached` (the same, then the program is run as `run_llvm_ran` runs
it). Each step that fails falls through to the full build, which starts from the beginning;
nothing has been printed or written but the output's directory, which the full build makes too.
The steps that can stop a build with a message (no clang, a clang older than LLVM 17, the crypto
backend, the C core unreadable) are the driver's own and come in the order a full build has
them. clang's `--version` is asked once on this path (`driver.clang_said`) where a full build
asks three times (`llvm_f0x`, `llvm_cc`, `tool_of`).

**What a build prints.** Nothing is replayed, because there is nothing to replay: main.ei exits
with the diagnostics when there is one (then no manifest is written), and a build with none
prints nothing; lints are `eiderc lint`'s, not a build's. `eiderc test`'s report is the test
program's.

**Fall back** (a full build, always correct): no manifest for the key; a damaged one; any
answer that differs; another tool answer; the units' command differs; the linked program is
not in the cache (trimmed, cleaned, or never linked with these flags, compilers and libraries).
No manifest at all: `EIDER_CACHE=off`, `EIDER_MANIFEST=0` or `off` (`driver.manifest_on`),
`build --lib`, `--wasm`, `--wasm-core`, `--object`, `test --coverage`, `--watch`'s own process
(the builds it starts have one), a compiler that can't read its own binary.

**The cache.** `man/` is a kind like `obj/` and `bin/`: `cache size` counts it, `trim` removes
the least recently used, `clean` all. A hit marks the linked program used, as every link lookup
does; the units' objects and the manifest are marked when the manifest was last marked more
than five minutes ago (`manifest.TOUCH_MS`, under the ten minutes of `build.GRACE_MS`), so a
hit on a network file system is not one write per object. Losing a manifest costs one full
build's front end; losing objects whose program is still there costs nothing until an edit.

**Not safe to assume, and so not assumed**: that a file with the same size and time is the same
file (every file is read and hashed: 2.15 MB for the compiler); that an eiderc with the same
version is the same compiler (the binary is hashed: 2.8 MB); that the tools are the ones of
the last build (they are asked). What is assumed: that nothing changes a file between the
check and the use of the cached program, which is the full build's own assumption between its
read and its link; and SHA-256.

## C8.119: values read in place (#11)

The last criterion of #11 ("std accessors can return a reference"), as far as it can go without
a new form of the language. The design, the measurements and the argument are in
docs/design/projections.md; this is what check.ei does. Nothing here changes what a program
means, accepts a program that was rejected or rejects one that was accepted: only `clone` and
`drop` statements disappear from the IR, and only where the `drop` that disappears could do
nothing but free memory (`drop_seen`, below). A `get` of a value with a user `Drop` anywhere
in it has the IR of 0.10.3.

A **lent** value is read where it is (an `S_READ`, bitwise), is not registered in a frame, and is
never dropped. Whoever holds the memory keeps holding it for as long as the lent value is used.

- **A: bindings of a temporary** (`lends`, `bind_value`). A pattern binding or a `for` variable
  that is not `mut` reads its part instead of owning a copy of it when the scrutinee is a
  temporary the enclosing frame owns: a fresh scrutinee (`Scrut.fresh`: `is_fresh` of its
  operand), the initializer of a `let` pattern, the List `for_each` walks (its snapshot, or a
  Map's entries), the item `for_iter`'s `next` returned, the element local of a `for` pattern.
  The frame drops the temporary after the binding's scope. Not for a `mut` binding, not in a
  generator (`c.g.on`: locals are saved in the frame as values that own what they hold), not for
  the variable of a loop over an array.
- **B: a matched `get`** (`lend_scrutinee`, `lend_get`, `get_result`). For `match X.get(k)` and
  `if let P = X.get(k)`: when `X` is a plain place with a root of its own (`own_root`,
  `plain_ty`: a Map, a List or a Box), `get` is the builtin, its arguments cannot write the root
  (`lend_args`), and no guard or arm can (`lend_expr`, `lend_stmt`, `lend_block`), `compile_match`
  sets `Refs.lend` to the receiver's node. The `M_GET` branch of `heap_method` that evaluates
  that node returns its operand without the `S_CLONE` (`get_result`) and records the temporary
  in `Refs.lent`; `mk_fresh` leaves a lent operand unregistered, and `Scrut.fresh` is set, so
  rule A makes the bindings read it. Any other caller of `get` gets the clone.
- **C: a part of a `get`** (`lend_chain`, `part_read`). `EField` and `EIndex` in `expr_raw` go
  through `part_read`: for `G.f`, `G.f[i].g` with `G` a `get` that may lend and no index that
  can write (`expr_writes(idx, NONE)`), the place is built over the lent value and read at once;
  a part that owns memory is cloned there and registered (`mk_fresh`), a scalar is just read.
- **D: the receiver of a method without arguments** (`method_call_w`). `n.d == 0` and the
  receiver is such a `get` or chain: the receiver is evaluated with `Refs.lend` set. The call
  passes it as it passes any operand that is not fresh (a read-only reference); results are
  values of their own.

**The scan** (`lend_expr`) is syntactic, over the AST of the guards and arms, before they are
checked: names declared inside them are not in scope yet. It answers "may write the root" for
an assignment to a place rooted at the root or at a reference (`lend_place`: `place_may_write`),
a method on such a place that is not `reads_only` (and not `Box.get`), an `inout` argument that
names one, a `let mut` or `mut` binding over one (an alias the scan could not follow later), a
reflected or `comptime` form, and every node kind it does not list. It may answer yes too
often (a shadowing name, a user method that only reads): the cost is the copy 0.10.3 made.

**Why no reference is recorded.** A lent `get` is not a reference of C8.6: it has no `RefInfo`,
no `N_DEF`, no protection (E0308), and no `S_ADDR`. The protection rule rejects a write while a
reference is used; here a possible write means the copy is made, so nothing is rejected.

**When the drop can be seen** (`drop_seen`). The clone `get` makes is registered by `expr`'s
`mk_fresh` in the enclosing block's frame, so in 0.10.3 it holds the value to the end of that
block; a lent `get` holds nothing, and the last holder could go earlier (a `remove` in the same
block). Where that drop frees memory nothing can tell; where it runs code the order of effects
would change. `drop_seen(ty)` is asked in `lend_get` (so the scan is not even run) and again in
`get_result` (the rule itself, whatever armed it): true for a record or an enum with a `Drop`
impl (`has_drop`, `custom(TR_DROP)`) or a generator type, for any kind it does not look into
(`T_TASK`, `T_CHAN`, `T_MUTEX`, `T_REF`, `T_FN`, `T_DYN`, `T_PARAM`, a poisoned or missing
type), and for a List, a Map, a Box, an array, a tuple, a record or an enum one of whose parts
is; types are instances by then, so a generic argument is looked at as the field it became. A
type met again on the way down (a recursive record) is decided by its other parts. Rule A is
not conditioned: its holder is a registered temporary that is dropped where it was, after the
binding, so the binding's copy never was the last holder.

**`Refs.lend`, `Refs.lend_f`, `Refs.took`, `Refs.lent`.** `lend` is the receiver node of the one
`get` allowed to lend, in IR function `lend_f`; the `get` that matches both clears it, lent or
not. The three consumers arm it with `lend_arm` and end with `lend_end`, which puts back what
was armed before and says whether *their* `get` lent (`took`): a `get` in an index, an argument
or a closure body checked in between arms and ends its own and leaves the outer state as it
found it. `lent` is a set of (IR function, temporary): once a result is lent that is true of
the temporary for good (`is_lent`), so `mk_fresh` (in `expr`, and anywhere else) never
registers it and `part_read` always copies a part that owns out of it, whatever was checked
after the `get`. `begin_body` disarms, so nothing is armed across two function bodies; a
closure body or an instance checked while something is armed is another IR function and does
not match `lend_f`.

**Measured** (docs/design/projections.md has the table; records of about 300 bytes, five owned
fields, ns per access): `match m.get(k)` 166 to 19, `if let Some(v) = m.get(k)` 171 to 20,
`for x in xs` 51 to 0, `for (k, v) in m` 213 to 87, `b.get().field` 64 to 1,
`m.get(k).is_some()` 114 to 34, `m.get(k).unwrap().field` 176 to 95 (the copy `unwrap` returns
stays). In the IR of the compiler itself 3032 `clone` statements become 2460; the binary is
35 KB smaller; a full build of it takes the same time (8.5 to 9.4 s before and after, 4 shared
cores). Of 304 programs (tests/run, compiler/tests/run, tests/std, tests/safety), 154 have the
same IR as under 0.10.3 and the others differ in `clone`, `drop` and `read` statements only;
where the IR is the same the LLVM is the same to the byte.

**Left out**: `let v = m.get(k)` (the `let` owns the value: making it a reference would raise
E0308 in programs that compile), `get` as an argument, `opt.unwrap()` and user accessors (they
return values), `m[k]`. docs/design/projections.md, "For a minor release".

Tests: tests/safety/fail/s9_* (19: writes through a lent binding or a `get`),
tests/safety/pass/s9_a_matched_get_survives_a_write.ei, s9_a_loop_variable_survives_a_write.ei,
tests/safety/run/s9_matched_get_then_write.ei, s9_matched_get_then_write_in_an_expression.ei,
s9_binding_reads_a_temporary.ei,
s9_field_of_a_get.ei, s9_method_on_a_get.ei, s9_get_under_ref_and_mutex.ei,
s9_value_read_in_place_crosses_to_a_thread.ei, s9_defer_writes_after_a_value_read_in_place.ei
(outputs recorded with 0.10.3), s9_drop_time_of_a_get.ei, s9_drop_time_of_a_binding.ei,
s9_drop_closes_a_descriptor.ei (the order of drops of 0.10.3), s9_get_in_the_index_of_a_get.ei,
s9_names_declared_in_an_arm.ei, tests/safety/diff/gen4.ei (with element types whose `Drop`
logs), compiler/tests/ir/lend.ei (`nested_part`: the clone of the part is there; `with_drop`:
every clone of 0.10.3 is there).
## C8.120: static tables (#272)

Decision C975. A `comptime` constant whose value is a List of plain data is laid out in the
program's read-only data when the program is built, and a use reads it in place: no code builds
it, nothing is allocated, and its count is never written. Code: check.ei (`ct_static`, and its
two callers `ct_build` and `ident_value`), ir.ei (`B_LIST_STATIC`), llvm.ei (`static_list`,
`st_val`, the two count helpers `buf_inc` and `buf_dec`), interp.ei (`unpack`), core/eider_rt.h
(`EI_BUF_STATIC`, `ei_buf_inc`, `ei_buf_dec`), core/eider_rt.c and core/wasm/eider_rt.c
(`ei_buf_free`). Tests: compiler/tests/run/static_table.ei, compiler/tests/wasm/tables.ei,
tests/std/unicode*.ei (std/unicode_data.ei is tables since this change).

**Which values.** Nothing is new in the language: the constant is C8.100's, `const X: T =
comptime expr`, and so is the packed value the evaluator leaves. `ct_static` reads that value
against the type and says whether a non-empty List in it can be static: every part is an
integer, a bool, `()`, text without a NUL byte (a `str` or a `String`), a tuple, an array, an
enum value, a record without `Drop`, or a List of such. So `List[u32]`, `List[Range]` for a
record of integers, `List[(str, List[u16])]` and a List of enum values with String payloads all
are; a part that is a `Box` (or any type the list above does not name) makes the List that
holds it an ordinary one, built at each use as before. The test is on the value, not on the
type: a `List[Option[Box[T]]]` whose elements are all `None`, or a List of an enum with a Map
variant that holds only payload-free variants, has nothing but plain parts and is static (a
copy that later gains a Box or a Map is an ordinary List by then). The rule is applied wherever `ct_build`
meets a List, so a record constant with a List field has a static field and a List of Boxes
of Lists has static inner Lists. An empty List has no buffer and is `List.new()` as before; a
String or a record that is not inside a List is built as before (`B_STR_FROM`, `S_RECORD`).
A constant that is a static List as a whole is `B_LIST_STATIC` of the constant's own packed
operand at every use; a List inside a constant is `B_LIST_STATIC` of its slice of the bytes.

**The layout** (llvm.ei). One private constant `@.q<n>` per packed value and type (the backend
keeps them by the hash of the bytes and compares on a hit, so the uses of one constant, each of
which packs a slice again, share one). It is the bytes the value would have in memory, as a
chain of shared buffers: each is the 16-byte header and then its elements, with llvm_abi.ei's
size, alignment and field offsets for the target (the tag and the union of an enum, the
padding of a record, 4-byte pointers on wasm32; little-endian, as every target is). The List's
own buffer is first; the buffers of the Lists and Strings inside it follow, 16-aligned, and
the text of each `str`, NUL-terminated. A pointer is its target's address inside the same
constant (`getelementptr inbounds (i8, ptr @.q<n>, i64 <offset>)`), so the constant names
nothing else and llvm_units.ei copies it into a unit like any private constant; runs of bytes
between pointers are `[n x i8] c"..."`, which clang reads faster than typed fields. A table
with no pointer is one such string. The value of `B_LIST_STATIC` is `{ @.q<n> + 16, n, n }`:
three stores. A constant used from several units is in each of them, as an embedded file is
(C8.87); the uses of a table are best kept in one module, behind functions.

**The count.** A static buffer's header holds `EI_BUF_STATIC`, a count of all ones (2^64 - 1),
and the places that change a count leave that value alone: `ei_buf_inc` and `ei_buf_dec` in
eider_rt.h for the C core, and `buf_inc` and `buf_dec` in llvm.ei for the inline IR, when
their `st` argument says the buffer may be static. That is the clone and the drop glue of a
List only: a Map or a Box is never static, and a String inside a table, whose buffer is static
too, is copied and dropped by the core (`ei_share_String`, `ei_drop_String`, `ei_str_unique`),
which uses the two eider_rt.h helpers. The inline test is on the value they compute anyway: the clone stores `n + 1` unless it is 0, the
drop stores `n - 1` unless it is negative (`icmp sge`), so each is one compare and a branch.
Nothing else writes a header (`ei_buf_alloc` makes one, `ei_buf_grow` moves one that has a
single holder). So:

- A copy of a static List is the same three words and no write; a drop is no write, and never
  "the last": the elements are never dropped and the buffer is never freed. `ei_buf_free`
  refuses a static buffer as a second lock.
- `ei_buf_shared` is true for it (the count is above one) and `buf_single` false, without a
  change to either: every place that writes through a buffer asks one of the two first, as it
  must for a buffer with a second holder, so a change to a copy (`push`, `x[i] = v`, a field
  of an element, `push_str` on a String inside) copies first. `uniq_` allocates `cap`
  elements, clones each (a String or List inside a static element is a static buffer itself:
  its clone is the same pointer, no count) and "lets go" of the old buffer, which is a no-op.
  The copy is an ordinary buffer from then on.
- The argument is: a static buffer behaves as a buffer one holder of which never lets go, and
  the generated code and the core are already correct for that; the only code that is new is
  the code that must not write the count.
- Threads. Counts are not atomic because a buffer is reachable from one thread at a time
  (core/RUNTIME.md). A static buffer is reachable from all of them and that is sound because
  nobody writes it: the header and the data are in a `constant`, which the linker places in a
  read-only segment (a write would fault, not race). `own_` (before a value crosses to another
  thread) is `uniq_` at every level, so a static List that is *sent* (captured by a `spawn`
  closure from a local, `Chan.send`, `Mutex.new`) is copied like any shared buffer; a task
  that names the constant reads it in place.
- `ei_buf_count` (tests) is 2^64 - 1 for one. `-DEI_RT_COUNT_ALLOCS` never sees it (it was never
  allocated), and the profiler's `mem` events neither.

**What does not change.** The typed IR of a program without such a constant is the same, and
so are the recorded `.ir` dumps; its LLVM IR differs only in the test in `buf_inc` and `buf_dec`,
in every program that copies or drops a List. A program's output is
the same in every case: the list has the same elements, `len`, and (being shared) is copied
before a change exactly where a list with another holder would be; its `cap` is its `len`
(0.10.3 built it by pushes, so the capacity was the growth sequence's; no program can observe
a List's capacity). What a program can observe is time and memory: a use no longer allocates.
The comptime interpreter (`B_LIST_STATIC` in interp.ei) unpacks the value into an ordinary list,
so another comptime constant reads a table as before.

**Cost of the test** on programs without tables: the compiler itself (the 0.10.3
source, built by the compiler before and after) has 2,663,822 and 2,719,406 bytes of text, 2.1%
more, all of it in List clone and drop glue; its run time (`emit-llvm` of itself, medians of
repeated runs) did not move outside the noise. An earlier form that tested every shared buffer
(String, Map, Box) and used the top bit cost 61 KB and bought nothing.

**std/unicode_data.ei** was 598 KB of generated functions (balanced trees of comparisons, cut
into chunks reached through function values so that clang's -O2 would take them one at a time);
scripts/gen-unicode.py now writes each table as its sorted ranges: a `List[u32]` of the code
points where a range starts and a List of the values (`u8`, `u16`, `u32`, `u64` or `str` as
the values need), found by one binary search (`seg`). A range of a case mapping holds an
operation and operand (`seg_apply`: a constant, `c + a`, `c - a`, or one of four forms for runs
where every second code point maps to its neighbour), as the trees' leaves did. The public
functions and their results are the same for every argument: tests/std/unicode.ei,
unicode_norm.ei and unicode_break.ei pass unchanged, and every lookup of the new module was
compared with the old one's (all eleven functions for every `c` below 0x120000 and at the ends
of `u32`; `composition` for every pair some code point decomposes to and its neighbours, and
20 million other pairs). Measured on
x86-64 with clang, for a small program that calls each kind of lookup, built by this compiler
with the old data and with the new: the module's unit is 2,697,827 and 418,793 bytes of IR and
takes clang 1140 ms and 41 ms at -O2 (162 and 23 ms at `--no-opt`); a whole build with the C
core's objects cached takes 1629 and 651 ms (median; 522 and 483 ms at `--no-opt`); the binary
is 444,272 and 350,792 bytes (627,568 and 439,520 at `--no-opt`). The front end pays about
90 ms for evaluating and packing the 23 tables on each build that is not served from the
cache. The source is 597,946 and 295,843 bytes. A compiler older than this change would
compile the new module to code that rebuilds a table at every lookup; std is released with
its compiler, so no such pair exists.

Not done: an embedded file (`comptime embed`, C8.87) is still copied at each use, though the
count would now allow a static `List[u8]`; a constant is still not a `match` pattern; a List
literal as a plain constant initializer (`const X: List[u32] = List[1, 2]` without `comptime`)
is still E0504. One table shared by several units (above) wants a hidden symbol in one of them.

## C8.121: a reference is in use until the access through it is made (#279)

Decision C978. A soundness bug as old as references (present in 0.10.2 and before; not from
"C8.113" or "C8.119"), found while the ownership specification was written (#187).

**The cause.** The protection rule's liveness (`lv_block`) is a backward pass over the IR, and
the only use it saw was the `N_USE` that `local_place` notes when the checker resolves the
*name* of a reference to its place (`expr_raw`'s `EIdent`, `place_expr`, `call`). Resolving the
name emits nothing else: a place is an id, and the statement that reads or writes it
(`S_READ`, `S_STORE`, `S_DROP`, a place argument of `S_CALL` or `S_BUILTIN`...) is emitted
later, after the index, the assigned value and the later arguments have been checked and
their statements emitted. For `print(o[wreck(inout xs)])` the IR was

    note use o          <- where the name stands
    note write xs       <- `wreck(inout xs)`: o is not live after this note
    %t = call wreck(inout xs)
    %v = read o[%t]     <- the access, through a pointer nothing protected

When no later statement used `o`, it was dead at the write: no E0308, no entry in
`Refs.refresh` (the pointer was not set again) and no `share_note` (a mutable alias's path was
not made unique again after an operand that copied the variable). The access then went through
a pointer to freed memory, read or wrote a payload of another variant, or wrote into a buffer
a copy shared (the copy changed too).

**The rule.** A reference is in use from its binding to the last statement that reaches memory
through it. `emit` (check.ei) asks `note_access` for every statement it appends: for the place
of an `S_READ`, `S_STORE`, `S_TAG`, `S_DROP`, `S_MOVE` or `S_CHECK`, and for each place
argument (`ARG_PLACE`) of an `S_CALL`, `S_CALLV`, `S_BUILTIN`, `S_DYNCALL` or `S_CLOSURE`,
`place_ref` finds the reference the place is reached through and an `N_USE` is noted just
before the statement (and before the statement's own `N_WRITE`, so a write through an alias is
still checked against what is live after it). `new_ref` notes one for the reference a new
reference is bound through (`let q = o[i]`: the binding re-derives `q`'s place from the
variable, after `i` was evaluated). `place_ref`: a place rooted at an `L_REF` local belongs to
that pointer reference; for a reference that is no pointer (a path through the variable's own
storage or an enum payload, any reference in a generator), `Refs.aplace` maps the place id the
reference stands for to it, and the nearest such base of the place is taken (place ids are
never shared between two expressions, so a variable's own place is never mistaken for a
reference's). The `N_USE` at the name stays.

Nothing else changes: with the reference live across the operands, the existing machinery
decides, as it does between two statements.

- **An operand that frees, moves or replaces what the reference points into** (`invalidates`),
  or that changes what a read-only reference names (`overlaps`), is E0308 at the operand. This
  is what the same code gets when the reference has one more use after the statement. Forms:
  through a mutable alias `a = f()`, `a.x = f()`, `a[i] = f()`, `a[f()] = v`, `a[i] += f()`,
  `a.x = a.x + f()`, `a.replace(f())`, `a[f()].take()`, `a.push(f())` and every other builtin
  whose receiver is the alias's place (`insert`, `extend`, `truncate`, `swap`, `remove`,
  `push_str`...), `a.field.push(f())`, `g(inout a, f())`, `a.method(f())` with `inout self`;
  through a `mut` pattern binding, the same; through a read-only reference or pattern binding
  `o[f()]`, `o.field[f()]` wherever the element is read (an operand of an operator, a cast, an
  interpolated string, a `match` scrutinee, a `for` bound, the initialiser of a `let`) and
  `let q = o[f()]`.
- **An operand that writes a place the reference does not overlap but that moves a buffer on
  its path** (copy-on-write un-sharing: another field of the element it points into) is
  followed by an `S_ADDR` that sets the pointer again (`refresh_needed`, `strip_notes`).
- **An operand that may share a buffer on a live mutable alias's path** (`retains`: a call, a
  clone) is followed by the `S_ADDR` with `b = 1` that makes the path the alias's own again
  (`share_note`), so `a.push(stash(xs, inout saved))` pushes into the variable and leaves the
  copy as it was, and in `f(inout a, same(xs))` the callee gets two Lists.

**Why reject and not reorder.** The other candidates were evaluating the operands first and
taking the pointer afterwards, or re-deriving the place at the access. Both give the access a
meaning only when the write left an element at the same path; when it did not they trap (the
form without a reference, `xs[1].tags[wreck(inout xs)]`, traps with index out of bounds) or,
for a payload of a variant that is gone, have nothing to check. And a read-only reference
would show the value after the write, which the protection rule exists to prevent ("Scalars
are copied"). E0308 is what one more use of the reference already gives, the message and the
fix (`.copy()` at the binding) fit, and the operand can always be evaluated in a statement
before the reference is bound.

**What stays as it was.** Where the reference is an operand that is read (an ordinary
argument, a read-only receiver, an operand of `==`, a tuple or List element, a part of an
interpolated string, the receiver of `len`, `byte`, `slice`, `contains`, `get`), the `S_READ`
is emitted where the name stands and a later operand that can write the variable makes it a
snapshot ("C8.116"): the read is the last use, and these programs are accepted and print what
they printed.

**Newly rejected that did not corrupt memory.** Three shapes were accepted and safe, and are
E0308 now because the rule is one rule: (1) a read-only reference into the variable's own
storage (no pointer: `let o = p.items` with `p` a record without `Drop`) indexed by an operand
that writes `p`: the place was re-derived after the write, so the read-only name showed the
new value; (2) the same accesses in a generator, where no reference is a pointer: they trapped
or reached the new element; (3) `let q = o[f(inout xs)]` through a pointer reference: `q` was
re-derived from the variable and its bounds checked. None occurs in the compiler, std,
packages/, the tests or the sibling libraries.

**Measured.** `eiderc check` of every `.ei` file of this repository and of the
21 sibling repositories (2540 files, 1130 of them programs that check on their own) gives the same
output before and after, byte for byte: nothing is newly rejected. The IR of the compiler
itself is identical (370796 lines); of the programs, one differs
(compiler/tests/run/refs.ei: one more `addr unique` after a `string_from` between an alias's
name and a `push` through it). `eiderc check compiler/main.ei`: 0.64 s before, 0.66 s after (median of 6, a
shared machine; `note_access` runs only in functions that bind a reference).

**Not done.** `note_access` lists the statement kinds that take a place; a new kind that
does must be added there (nothing enforces it; S_ADDR is handled in `new_ref`). A use is not
noted for a *borrow* (the temporary an `S_READ` fills) that is used after a later operand:
that is the snapshot rule's job ("C8.116").

Tests: tests/checks/fail/e0308_operand_*.ei (28, one per form), tests/safety/fail/s9_an_index_*,
s9_a_pushed_value_*, s9_an_argument_*; tests/safety/run/
s9_alias_unique_again_after_an_operand_shares.ei,
s9_reference_set_again_after_an_operand_moves.ei (both crash or print wrong values with
0.10.5), s9_reference_read_before_an_operand_writes.ei (the forms that stay accepted; the
output of 0.10.5); tests/safety/diff/gen5.ei (accepted programs against the compile-time
interpreter, and rejected ones counted: one E0308 per function).

## C8.122: the sanitizers instrument the generated code (#280)

Decision C979. `--sanitize`, `--race` and `EIDER_CFLAGS=-fsanitize=...` passed the flag to clang
for the IR, and clang instrumented nothing of it: its AddressSanitizer, ThreadSanitizer,
MemorySanitizer and HWAddressSanitizer passes skip a function that does not carry the
sanitizer's attribute, which clang's C front end gives every C function and which the backend
never wrote. Only the C core and the intercepted libc calls were checked
(docs/design/memory-safety.md, "Sanitizers", says what that means for the evidence recorded
up to 0.10.5).

**What is emitted.** driver.ei (`sanitize_mask`, `sanitize_mask_of`) reads `EIDER_CFLAGS`, where
sanitize.ei puts the flags of `--sanitize` and `--race`: each `-fsanitize=<list>` adds its
`address`, `thread`, `memory` and `hwaddress`, each `-fno-sanitize=<list>` takes its own away,
in the order written. main.ei gives the mask to `llvm.program_prof` (`san`; 0 for a WebAssembly
target, which has no sanitizer). llvm.ei appends `sanitize_address`, `sanitize_thread`,
`sanitize_memory`, `sanitize_hwaddress` (`san_attr`) to the header of every function it
defines: there are four places that write a `define` (a program function or closure:
`function`; a glue function: drop, clone, uniqueness, comparison, hashing, formatting, task and
generator entry points, the test driver's pieces; an export or other external wrapper; and
`main`), and the units of llvm_units.ei are cut from that text, so every unit's copy has it.
`undefined` and the other names of a list change nothing: clang inserts UBSan's checks while
it compiles C, so they apply to the C core only, and the language's own traps (overflow,
conversion, division, shift, index) are the checks of generated code.

**Without a sanitizer** the mask is 0 and nothing is appended: the IR is byte for byte what it
was (the recorded `.ir`/`.ll` tests and the oracle are unchanged, and the compiler built by
itself is a fixed point as before).

**Cache.** A unit's key already has clang's whole command, so an instrumented object is never
taken for a plain one. The manifest key (C8.118) has the options that decide what the front end
makes, and `EIDER_CFLAGS` was not one of them; the mask now is (added to the key only when it
is not 0, so the keys of builds without a sanitizer are those of 0.10.5).

**What instrumentation needed, checked one by one.**

- *Stack.* ASan's stack instrumentation handles the allocas of the entry block; every `alloca`
  the backend writes is there (checked on the compiler's own IR: 68,347 allocas in 3,607
  functions, none elsewhere).
- *Globals.* String constants and static tables (`@.q<n>`, C8.120) were already instrumented:
  ASan's module pass gives every global of a module built with the flag a redzone and needs no
  function attribute. A table's nested buffers are reached through constant expressions into
  the same global, which the pass rewrites with it; nothing depends on two globals being
  adjacent.
- *Heap.* The runtime allocates every buffer with malloc, realloc and free
  (core/eider_rt.c `ei_alloc`, `ei_buf_*`), so a freed buffer is poisoned and quarantined by
  ASan with no help; there is no pool or free list of buffers. (`--profile mem` routes them
  through the profiler's accounting, which still calls malloc.)
- *Tasks.* The context switch is assembly, and the runtime has told ASan and TSan about every
  switch since tasks exist (`__sanitizer_start_switch_fiber`/`finish`, `__tsan_create_fiber`,
  `__tsan_switch_to_fiber`). Instrumented frames of generated code on task stacks need
  nothing more. A stack is kept for reuse only after its task ran to the end, so no poisoned
  frame is left on it apart from the runtime's own entry frame, which the next task puts in the
  same place.
- *Traps.* A trap is a call of a `noreturn` runtime function; ASan's pass inserts
  `__asan_handle_no_return` before it. A contained trap (`Task.catch`, the test driver) leaves
  by `longjmp`, which ASan and TSan intercept.
- *Frame size.* Instrumented frames are larger and a sanitizer build runs `main` on 8 MiB
  (core/eider_rt.c `EI_MAIN_STACK_DEFAULT`), so the bounded recursion of
  compiler/tests/run/stack_overflow_main.ei and stack_overflow_big_frame.ei overflows at -O0
  under ASan; at -O2, which scripts/test-compiler.sh's sanitizer pass uses, both pass.

**Tests.** tests/safety/san (run by tests/safety/run.sh): the attributes for each flag form
and byte-identical IR without one; then, where the C compiler has the sanitizer, hooks.c
(test-only C that sets the count of a shared buffer, or poisons its tail) makes generated code
perform a heap use-after-free (uaf.ei), a store past the declared end (oob.ei) and a data
race between two threads (race.ei): ASan and TSan must report each, and clean.ei must run
clean under both. With the compiler of 0.10.5 all three bugs run to the end with no report.
The five reproducers of #279: built by 0.10.5 with `-fsanitize=address`, none is reported as a
bad access (one faults on a wild pointer); built with this change, three stop with
`heap-use-after-free` at the first bad load.

**Measured** (x86-64, clang 23, a loaded machine; the compiler itself, built at -O2, running
`check compiler/main.ei`, best of three): plain 2.87 MB and 0.7 s; `-fsanitize=address` as
0.10.5 built it (only the core instrumented) 5.75 MB and 1.2 s; `-fsanitize=address` now
9.67 MB and 2.8 s (3.4 times the size and 4 times the time of the plain build);
`-fsanitize=thread` now 4.83 MB and 3.8 s (1.7 and 5 times). A small program's size is the
sanitizer's runtime library either way (194 KB plain, 2.2 MB with ASan, 1.8 MB with TSan). The
results of the first instrumented runs of the test suites are in
docs/design/memory-safety.md, "Sanitizers".

**Not done.** MemorySanitizer and HWAddressSanitizer get their attribute and are not tested
(MSan needs every library instrumented; HWASan is AArch64). No IR-level equivalent of UBSan's
checks of loaded `bool` and enum values. A sanitizer build of a WebAssembly module is not a
thing. Reports name `f_<function>.i` symbols and, with `-g`, `.ei` lines; nothing demangles
the glue names.

## C8.124: C calls a program's exports back (#289)

Decision C981. `eider_<name>` was emitted for each `export fn` by `build --lib` only; a program that
linked C code naming one got an undefined reference. `llvm.export_fns` now runs for programs and test
drivers too (never for a WebAssembly target). What differs from a library's wrapper:

- **The trap files** are not set: `main` has set them, and a library's `ei_set_file("lib")` would
  rename the program's later traps. A callback's trap names its real file and line.
- **`ei_callback_enter`/`_leave`** (core/RUNTIME.md "Callbacks from C") stand around the body, so a trap
  never leaves by a `longjmp` over C's frames and a wait never parks a task that has C's frames on its
  stack. Both were possible as soon as C could call back; a library's exports have the same C caller
  but no Eider code below it.
- **The symbol is `weak`**, and is left out when an `extern "c"` of the program binds the same name. So a
  program that linked before links to the same functions: C code with an `eider_<name>` of its own
  keeps it, and an extern still reaches the library's.

**Why no checker rule changes.** During an extern call the caller's values are reachable from the
callback only through its parameters, which are C-safe scalars, text and records of them: there are no
globals, an export takes no List, `Ref` or handle, and an `inout List[u8]` lent to C is known to Eider
only as the caller's place. So the exclusivity of `inout` and the counts of shared buffers, which are not atomic,
hold as before. The generated code gives extern declarations no attribute that says they don't call back.

**Not checked.** The capabilities an export uses are not added to those of the function that calls C:
the compiler doesn't know which externs call back. `ffi` already stands for code that may do anything.
The runtime sandbox has `main`'s capabilities.

A program without an `export fn` has the IR it had. Tests: tests/export/callback (static, shared, test
driver, one worker, OS threads for tasks, a thread of C's, C's own symbol; `CB_TARGET` for static musl).

`build --lib` also passes `EIDER_CFLAGS` to the link of the shared library, as program builds do: `-L<dir>` was
missing there, so `-l <name>` was found only in the system's directories (`cannot find -l<name>`).

## C8.125: eider-pkg on big packages (#293)

Decision C982. An SDK of 459 generated modules (115 MB of source) took `eider-pkg fetch` three
minutes and 2 GB, every time. Two causes:

- *Hashing*, four fifths of the time. `packages/pkg/sha256.ei` was written before the bitwise
  operators: AND went through a byte table and XOR through AND, about 1 MB/s. It is now the
  compiler's `sha256.ei` (some 190 MB/s) and doesn't copy its input. The content hash itself
  (`store.tree_hash`) is unchanged, and so is when it is computed: on every use.
- *The capability probe* ("C8.5: capabilities per package"), the rest and all the memory: one `eiderc caps` parsed and held every module.
  The modules are now split, in order, into probes of about 4 MB of source (`caps.parts`), up
  to 8 at a time (one per processor). The union, taken in order, is what one program gives,
  first places included: a use new to a part is in a module no earlier part loaded, and those
  are loaded in the order they would have been.

The answers are kept in `$EIDER_HOME/caps/<key>`. The key hashes the compiler's binary, the
package's name, entry and module list, and the name and content hash of the package and all it
depends on; those hashes were checked against the files in the same run. No key, so nothing
kept: a path package among them (no recorded hash), a directory the content hash leaves out
(`.git`, `deps`, `.vendor`) inside one of them, or a compiler that is a script or is found on
`PATH`. core and std are not in the key: they don't change what the package's own files say.

*Tampering.* The store is not trusted, which is why its packages are hashed. A kept answer is
used only when it says exactly what `eider.toml` grants and no check fails (`settled`);
otherwise, and always for `add`, the compiler is asked. So a forged one can't widen, narrow or
print a grant. It can hide that a package uses more than it is granted, at fetch only: the
build computes the uses from the sources and refuses the import (E0204).

## C8.126: one owner on several threads (#296)

Decision C983. A record with its own Drop is a counted buffer ("C8.4", Drop). The count is not
atomic, so `own_` gave the value a buffer of its own where it crosses to another thread
("C8.1"), and it did that with `uniq_`: what a write does, which makes a *second value*. Both
buffers then ran `drop`: a `std.fd.Owned` sent through a channel, or put in a `sync.Lock` (a
channel), was closed when the sender's variable went, under the receiver. A type with its own
Copy even ran it at each crossing.

- **The rule.** Crossing is an implicit copy like binding or passing: the holders on both sides
  hold one value, and `drop` runs when the last of them goes. Two values come only from `.copy()`
  and from a write to a value that has another holder, as on one thread.
- **How.** The buffers stay per thread, with their non-atomic counts, so nothing else in a
  program pays for this. The copies of one value share an atomic count of themselves, a small
  allocation made at the first crossing that needs one; the second word of the buffer's header
  (`ei_buf_hdr.owners`, 0 before) points to it. core/RUNTIME.md "One owner on several threads".
- **`own_`** of such a record with more than one holder makes a buffer with a copy of the fields
  (`rec_dup`; the type's own Copy doesn't run), links the two (`ei_owner_share`), and goes on into the
  fields, which get buffers of their own. With one holder there is nothing to copy, as before.
- **`drop_`**, at a buffer's last holder, first leaves the other copies (`ei_owner_leave`). When it
  was the last one it runs `drop`; otherwise only the fields and the buffer are freed. If
  `drop` itself sends the value away, the copy that `drop` ran on leaves again before it is freed.
- **`uniq_`**, before a write, also treats a buffer with copies elsewhere as shared. Without an own
  Copy it leaves them (the buffer is already this thread's alone), so of N holders that
  all write at once, N - 1 make a value of their own and the last writes in place. With an own
  Copy the new value is made from the old one before that is let go, so the resource is still
  there to be copied. The test for a header without a count is inline.
- **What crosses.** All crossings go through `own_at` (`tests/safety/crossing.sh`): spawn's captures,
  `Chan.send` (so `sync.Lock`, std/chan and std/task), Mutex `new`/`set`/`get`/`update`/`modify`,
  `Task.join`; and `own_` reaches a value inside records, enums, Lists, Maps, Boxes, tuples,
  arrays, closures' environments and `dyn` values.
- **Tests.** tests/safety/run/s11_a_value_with_drop_has_one_owner.ei: each of those, how often
  `drop` ran while a holder was left and at the end, writes on both sides, 5 threads
  that share, write and let go at once; also under ASan, TSan and the allocation counter.
  compiler/tests/run/traits_drop.ei: a value captured by four closures is dropped once (its recorded
  output had five drops, one per thread).

## C8.127: constants on types (#295, #292)

Decisions C987 and C988. `impl Span { pub const ZERO: Span = 0 }` declares a constant of the type,
read as `Span.ZERO`.

**One mechanism with module constants.** The parser gives the constant the symbol `Span.ZERO`, which no
identifier can spell, and puts it among the module's items, right before its impl (IConst `g`, `h`, `i`;
IImpl `[i/j]`). Everything that walks items then treats it as a module constant: comptime evaluation
(`consteval.ei`), the order of declarations, `pub` and `pub(pkg)`, keys with the module's prefix. `Self` in it is
replaced by the impl's target while parsing, since `__ct`, the function that evaluates it, is no method. What walks
the arena by position (`caps_of`, `mentions`, `embed_all`) must know that such an item lies inside
another: `first_node`, `holders`.

**Reading.** `check.type_const` runs for a field expression whose base is a name. `type_head` says whether
the name is a type there: not when a local, a constant or a type parameter has it, and the parser
has already read `u32.MAX` as a module's `MAX` when `u32` is an import alias. `C.tconsts` finds the constant by the
type's head and the name, so an impl in another module adds to the type as its methods do. In a pattern the
parser keeps the segment before the last (PName `d`); `lower_pat` asks `type_const_pat` after the
variants of the matched enum and before the module's constants. Both end in `value_pat`, so a constant
is the literal it holds to the pattern matrix.

**Leaving out in comptime evaluation.** An evaluator leaves out what names a constant still to be
evaluated. `X.NAME` counts as a use of every type constant `NAME` (C_TAG), whatever X is: that is known only
after checking, and leaving out too much only defers.

**The numeric types.** `num_bits` is the table of `u32.MAX` and the rest: constants the
compiler declares, found by the same lookups. They are not declared in core because the committed seed
has to parse core, and because they would then be items of every program. A program that names none has the
IR it had.

**What changed for programs that compiled.** An expression `u32.x` where `u32` is the type, and `Type.x` with
no variant `x`, were errors. A pattern was not: the parser dropped the qualifier, so `u32.MAX` meant the
module's own constant `MAX`, or was a binding that matches everything. Now it is the limit, and
`u32.` with any other name is E0110. A dotted name of a type without constants is read as before.

Tests: tests/run/type_consts.ei, num_limits.ei, num_limits_names.ei (a program's own `u32`), check/fail/*type_const*,
*num_limit*, ide/type_consts.ei, parse_ok/type_consts.ei, doc/shapes (all under compiler/tests).

## C8.130: expressions continued by an operator at the start of a line (#297)

Decision C985. Code: lex.ei (`continues`, `line_help`), parse.ei (`op_kind`), check.ei (`dropped_closure`).

```eider
let ok = n > 0
    && n != 7
    && a + b <= limit
```

**The rule.** Where a binary operator may follow an operand and the next token is a newline, the
first token after the newlines (and comments) decides: one of `&&` `==` `!=` `<=` `>=` `+` `/` `%` `^`
`<<` `>>` `+%` `-%` `*%` continues the expression, anything else ends it. Precedence and the tree
are those of the same tokens on one line.

**No valid program changes meaning.** The parser asks only at the end of an operand, where the
newline used to end the expression; what follows is then a statement, an arm, an item, an
attribute, a field or a closing bracket. None can begin with one of these: the prefix operators
are `-`, `!` and `~`; a pattern begins with a name, a literal, `-` or `(`; `//` and `/*` are comments
before they are operators; type arguments close with `]`, so `>>` is only the shift. So such a
line was always E0001. Compound assignments (`+=`) are other tokens and stay errors there.

**What is left out.** `-` is a prefix, `|` and `||` open a closure: their lines are valid today. `*`,
`&`, `<` and `>` can't begin an expression now, but are the usual spellings of prefixes and
brackets a later version might add; as errors they keep that open. Each of them (not `-`) gets
the help "to continue the line above, put `||` at its end", when the line above ends like an operand.

**E0124.** `let x = a` followed by `|| b` lost `b` without a message. `|| k` as a block's value must stay a
closure (a function may return it), so the line can't continue; instead a closure whose value is
dropped is an error. Every place that drops a value compiles it with the destination `D_DISCARD`
(`compile_value`), and that is where the closure is refused, so the rule needs no list of forms:
statements, bodies of loops, tests, generators and unit functions and closures, deferred code,
arms and branches, and the last line of nested blocks when the outermost value is dropped. Where
the block's value is used and has another type, the type error (E0401) has the same help.

**The formatter** indents by the same function, so a continuing line is one step in. It moves only
white space, so it never joins or splits lines.

**Syntax changes** (for the tree-sitter grammar): the external scanner's newline is no terminator
before these operators.

Tests: compiler/tests/run/line_operators.ei, parse_ok/line_operators.ei, parse/line_op_*.ei,
check/fail/e0124_*.ei, e0401_line_or_*.ei, check/pass/closure_values_used.ei.

## C8.131: endless instantiation (#294)

Decision C986. Code: check.ei ("Endless instantiation").

`type P[T] = { v: T, next: Box[P[List[T]]] }` is no E0108: every instance has a finite size, but each asks
for another, and resolving them recursed until the compiler's stack ended. A generic function
that calls itself with a larger type did the same on the heap, without end. Both are E0123 now,
at the declaration, naming the first two instances.

- **Types.** `inst_type` keeps the instances whose fields it is resolving. The 64th of one template
  inside itself is refused. Type arguments are resolved before the template that takes them, so
  a type written out hundreds deep, or a long chain of records, nests no template in itself.
- **Functions.** Bodies are checked from a list, not recursively; the instance that asked for each is
  known (`Inst.rq`). Going up from a new instance, those of the same function are counted when their
  type arguments are larger than in all before (`ty_size`: names and constructors as written). A
  serializer that walks a schema of a thousand types passes through `List[T].write` a thousand times,
  but not with sizes that grow 64 times.
- **Doubling.** `P[(T, T)]` reaches 2^64 names long before 64 levels, so a second instance inside itself
  is refused as soon as its arguments are larger than 50,000.
- **After the error** no further instance of that template or function is made inside itself, and the
  inner instances of a type are replaced by the error type. Otherwise two growing fields would
  still give 2^64 instances.

This finds every endless instantiation: there are finitely many declarations, so one of them must
come back without end, and with finitely many types of each size its arguments must grow.

Tests: compiler/tests/check/fail/e0123_*.ei, check/pass/generic_nesting_finite.ei.

## C8.132: a dropped line that starts with `-` (#299)

Decision C990. Code: check.ei (`dropped_minus`), lex.ei (`minus_help`).

`-` can't continue the line above (C8.130), because a line `-b` is valid: as a block's value, and as the
pattern of an arm. As a statement it does nothing, and after `let x = a` it is most often a lost operand. So
where a value is compiled with the destination `D_DISCARD`, as for a dropped closure, its leftmost operand
is looked at (down the left sides of the binary operators, since `- b * 2` is `(-b) * 2`). When that is a
negation, its `-` starts a line and the line above ends like an operand (`after_operand`, the test of
`line_help`), the line is E0124 with the help "to continue the line above, put `-` at its end".

`line_help` itself leaves `-` out: it is also asked for tokens the parser did not expect, where a `-` at the
start of a line is no hint of anything.

Tests: compiler/tests/check/fail/e0124_line_minus*.ei, compiler/tests/check/pass/line_minus_values.ei.
