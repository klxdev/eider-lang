# Editors

Two projects next to eider-lang give editors Eider support:

- **eider-analyzer**, a language server (LSP 3.17 over stdio) written in Eider. It asks the
  compiler itself for its analysis (`compiler/ide.ei`, the same code as `eiderc ide`), so
  diagnostics, positions and types are exactly the compiler's.
- **tree-sitter-eider**, a tree-sitter grammar with highlighting, folding, indentation and
  text-object queries.

The paths below are placeholders: `/path/to/eider-lang`, `/path/to/eider-analyzer` and
`/path/to/tree-sitter-eider` are wherever you cloned the three repositories.

## The language server: eider-analyzer

### What it does

| LSP feature | What you get |
|---|---|
| diagnostics | the compiler's errors (code, message, `help:`), for the open file and for an imported module that has the error |
| code actions | the compiler's machine-applicable fix as a quick fix |
| document symbols | types with their fields, variants and methods; functions, constants, traits, tests |
| go to definition, references | every name the checker resolved, across modules: locals, parameters, items, fields, methods, variants, module aliases |
| hover | the symbol's signature or type, and the type at the cursor |
| folding ranges | multi-line items and runs of imports |
| formatting | `eiderc fmt`'s layout for the whole buffer (format on save, `vim.lsp.buf.format()`); `eiderc fmt --write .` does the same from a shell |
| rename | any function, method, type, variant, field, constant, trait, parameter, local or label, from its declaration or a use, across files; refused with the reason for a module (rename its file instead), a keyword or taken name, a toolchain symbol, and when the renamed program would not compile (the server analyses it again with the edits applied) |
| renaming a file | when a `.ei` file is renamed or moved in the editor, the imports of that module in the other files follow (`import app.util`, `import app.util as u`, members of a group), and so do the uses `util.name` when the last segment changes and the import has no `as`, and `entry`/`main` in eider.toml. The edit is all or nothing: if an importer cannot be rewritten with certainty (a quoted import, a name that is not an identifier, a move out of the package) nothing is changed and the server's log says why. The editor must support `workspace/willRenameFiles` |
| signature help | the signature of the function, method, variant or record constructor being called, with the parameter the cursor is in (by position, or the one a named argument names) |
| inlay hints | the type of a `let`/`let mut` binding written without one, the parameter name before each positional argument (`by:`), and the capabilities a call needs from its caller, after the call (` uses io, net`); `initializationOptions.capabilityHints: false` turns the capability hints off |
| workspace symbols | types, variants, functions, methods, constants and traits of every `.ei` file under the workspace folders, open or not (not the toolchain's). Files that are not open are scanned lexically, once, and again when they change |
| code lenses | on each `test` block, `Run test` (the command `eider.runTest`, which the client runs: `eiderc test <file> --filter <name>`) and `Debug test`; on `fn main`, `Debug` (the command `eider.debug`, see below) |
| quick fix | besides the compiler's fixes, for a non-exhaustive `match`: "Add the missing arm" for the value the error names, and "Add all N missing arms" for every value the compiler lists (at most 13 at a time) |
| semantic tokens | namespaces, types, variants, fields, functions, methods, parameters, variables, constants, traits |
| completion | names in scope; after `.`, a module's public items or the fields and methods of the receiver's type |

Not provided: renaming an import alias or a directory of modules, renaming a symbol across packages
that are not analysed together, and a hint for a function's own `uses` on its declaration.
eider-analyzer's README lists them.

Unsaved buffers are analysed from memory (the compiler's overlays). Edits are debounced, so
a burst of typing costs one analysis. When a buffer doesn't parse, a lexical fallback
keeps the outline, completion and navigation working. A file's package root is the
nearest directory with an `eider.toml`.

### Debugging from the editor

There is no Eider debug adapter and none is needed: a program built with `-g` carries DWARF debug
information for the `.ei` files, which lldb and gdb read directly ([Debugging](../guide/debugging.md)).
The server tells the editor what to build and how to launch it.

A debug lens is the client command `eider.debug` with one argument, an object: `kind` (`test` or
`program`), `uri`, `file`, `test` (the test's name), `cwd` (the package root), `dir`, `build` (the
command line: `eiderc build [--test] -g --no-opt <file> -o <program>`), `program`, `args` and `env`
(for a test, `EIDER_TEST_FILTER`). The client creates `dir`, runs `build`, then sends
`workspace/executeCommand` with the command `eider.debugConfig` and the same object. The answer is
a launch configuration for `lldb-dap` (`type`, `request`, `program`, `args`, `cwd`, `env`, and
`preRunCommands` that load the toolchain's `debug/eider_lldb.py`), which the client starts: VS Code
with `vscode.debug.startDebugging(folder, config)`, Neovim with `require("dap").run(config)`.
eider-analyzer's README has both handlers written out. The test binary runs every test whose name
contains the filter. The launch configuration has not been tried against lldb-dap yet.

### Build it

It needs an eider-lang checkout, a C11 compiler and clang 17 or newer (eiderc builds
programs through LLVM IR), nothing else:

```sh
cd /path/to/eider-analyzer
EIDER_TOOLCHAIN=/path/to/eider-lang sh scripts/build.sh
```

Without `EIDER_TOOLCHAIN` the script uses the toolchain the `eider` command on `PATH` belongs to.
It links the toolchain as `target/toolchain` (the analyzer imports the compiler as a package,
`target/toolchain/compiler`), fetches the json package if `eider.lock` is missing, and writes
`target/bin/eider-analyzer`.

```text
eider-analyzer [--sync] [--verbose]   serve LSP on stdin/stdout (logs on stderr)
eider-analyzer --dump <file.ei>       print the analysis of a file
```

At run time it needs the toolchain (the prelude and the C core): set `EIDER_ROOT` to the
eider-lang checkout, or leave the binary in `target/bin/`, where the build links the
toolchain's `core/` and `std/` next to it.

### Neovim

Neovim 0.11 or later, with the built-in LSP client:

```text
vim.filetype.add({ extension = { ei = "eider" } })
vim.lsp.config("eider_analyzer", {
  cmd = { "/path/to/eider-analyzer/target/bin/eider-analyzer" },
  cmd_env = { EIDER_ROOT = "/path/to/eider-lang" },
  filetypes = { "eider" },
  root_markers = { "eider.toml", ".git" },
})
vim.lsp.enable("eider_analyzer")
```

With LazyVim this can go in any plugin spec file; LazyVim's LSP keymaps and completion
apply to every client.

### Other editors

Any editor that can run a stdio language server for `*.ei` files works:

- **Helix**: a `[language-server.eider-analyzer]` entry with `command` set to the binary
  and `environment = { EIDER_ROOT = "/path/to/eider-lang" }`, and a `[[language]]` entry
  for `eider` with `file-types = ["ei"]` that uses it.
- **VS Code** needs a small extension that starts the binary as a language client; none is
  published yet.

### Claude Code

The analyzer repository is also a Claude Code plugin marketplace (named `eider`) with one
plugin, `eider-lsp`, which gives Claude Code diagnostics after edits, go to definition,
references and hover for `.ei` files:

```sh
claude plugin marketplace add /path/to/eider-analyzer
claude plugin install eider-lsp@eider
```

The server is declared in the repository's `.claude-plugin/marketplace.json`, under
`lspServers`: its `command` is the absolute path of the built binary and its `env` sets
`EIDER_ROOT`. Both are machine-specific, so set them to your paths before installing, then
restart Claude Code.

```json
"lspServers": {
  "eider-analyzer": {
    "command": "/path/to/eider-analyzer/target/bin/eider-analyzer",
    "args": [],
    "env": { "EIDER_ROOT": "/path/to/eider-lang" },
    "extensionToLanguage": { ".ei": "eider" }
  }
}
```

## Syntax highlighting: tree-sitter-eider

The grammar follows the compiler's recursive-descent parser, with node names taken from the
compiler's AST (`function_declaration`, `method_call_expression`, `variant_pattern`, ...).
An external scanner handles Eider's newline-terminated statements the way the parser does.
Queries: `highlights.scm`, `locals.scm`, `folds.scm`, `indents.scm`, `injections.scm` and
`textobjects.scm` (functions, types, parameters, calls, blocks, loops, ... for
nvim-treesitter-textobjects).

The keywords and the primitive types are generated from the compiler's own tables
(`scripts/gen-lexicon.sh` reads `compiler/intern.ei` and `compiler/types.ei`; `--check` runs in
`scripts/check-eider-lang.sh`, so a keyword or type added to the compiler fails the tools leg until the
lexicon is regenerated). The rules are written by hand: the compiler's parser is recursive descent,
with no grammar to generate them from, and `check-eider-lang.sh` parses every `.ei` file of the
repository to keep them in step.

The tree-sitter CLI is a pinned development dependency:

```sh
cd /path/to/tree-sitter-eider
npm install                  # the pinned tree-sitter CLI, into node_modules/
npx tree-sitter generate     # grammar.js -> src/parser.c
npx tree-sitter test         # the corpus in test/corpus
npx tree-sitter parse FILE.ei
```

The grammar's rules are not generated from the compiler: the compiler's parser is hand-written
recursive descent, so there is no declarative grammar to generate them from, and only the
keywords and primitive types are generated (`scripts/gen-lexicon.sh`). A conformance check
guards against drift instead. `scripts/check-repo.sh /path/to/eider-lang` parses every `.ei`
file of the checkout that the compiler's own parser accepts (`eiderc parse` exits 0) and exits
1 if tree-sitter reports an `ERROR` or `MISSING` node in any of them. Files meant not to parse
are left out. `npm test` runs it when `EIDER_LANG` or `../eider-lang` points to a checkout, so
new syntax with a test file in eider-lang fails the grammar's tests until the grammar parses it.

### Neovim

With nvim-treesitter on its `main` branch, register the parser and the filetype:

```text
vim.filetype.add({ extension = { ei = "eider" } })

vim.api.nvim_create_autocmd("User", {
  pattern = "TSUpdate",
  callback = function()
    require("nvim-treesitter.parsers").eider = {
      install_info = { path = "/path/to/tree-sitter-eider", queries = "queries" },
      tier = 2,
    }
  end,
})
```

Then `:TSInstall eider` (the tree-sitter CLI must be on `PATH`, for example the
repository's `node_modules/.bin`); `:TSInstall! eider` rebuilds after a grammar change.
Enable the features for the filetype:

```text
vim.api.nvim_create_autocmd("FileType", {
  pattern = "eider",
  callback = function()
    vim.treesitter.start()
    vim.wo[0][0].foldexpr = "v:lua.vim.treesitter.foldexpr()"
    vim.wo[0][0].foldmethod = "expr"
    vim.bo.indentexpr = "v:lua.require'nvim-treesitter'.indentexpr()"
    vim.bo.commentstring = "// %s"
  end,
})
```

(LazyVim does the `FileType` part itself for every installed parser.)

### Known gaps

The grammar can't know which names are import aliases, so `alias.f(x)` parses as a method
call; and it trails the compiler on the newest syntax: bitwise operators, `let mut` and
`mut` patterns, `while let`, labeled loops, type aliases, `for (k, v)` patterns, string
escapes beyond `\n \t \" \\`, and method chains across lines are described in the
compiler's design notes ("Syntax changes" in each section of the repository's
`docs/compiler.md`) for the grammar to follow. Check the grammar's README for what it
covers today.

## From the command line

Tools that want the compiler's view without an editor can call it directly:

- `scripts/ei check --json file.ei`: diagnostics with fixes, one JSON object per line;
- `scripts/ei ide file.ei`: symbols, references and types (what the analyzer uses);
- `scripts/ei caps file.ei`: each package's capability use.

See [the compiler CLI](compiler.md).
