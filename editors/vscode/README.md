# Lython for VS Code

A minimal client of the lython language server: it starts `lython lsp` over stdio and shows what
that server answers — the diagnostics of the analysis, the hover of a name, the definition and the
references of it.

The server is `lython lsp` (see `docs/lsp.rst` and `docs/editors.rst`). This extension contributes
nothing of its own: no completion, no formatting, no semantic tokens. What it gives is the language
`lython` for the `.ly` files (a TextMate grammar of `syntaxes/lython.json`, a fallback until the
server answers semantic tokens) and the wiring of the executable and of the import paths.

## What the server answers

| request | answer |
|---|---|
| `initialize`, `shutdown`, `exit`, `ping` | the base protocol |
| `textDocument/didOpen`, `didChange`, `didClose` | the document is analysed; `textDocument/publishDiagnostics` follows |
| `textDocument/hover` | the type of the word and the docstring of its definition, as markdown |
| `textDocument/definition` | the location of the definition of the word |
| `textDocument/references` | every use of that definition in the open documents |

There is no completion, no `textDocument/documentSymbol`, no semantic tokens and no
`workspace/*`: a request the server does not answer is answered with a JSON-RPC error of the method
not found. The limits are the ones of `docs/lsp.rst`.

## Settings

| setting | default | what it does |
|---|---|---|
| `lython.path` | `lython` | the executable the server is started from. A bare name is looked up in the `PATH` of VS Code; a path is used as it is |
| `lython.importPaths` | `[]` | the extra import paths, passed as `lython lsp --path` (repeatable). Relative paths resolve against the workspace folder, which is the working directory the client starts the server in |
| `lython.traceServer` | `false` | the protocol messages in the Output panel ("Lython Language Server") |
| `lython.enablePyFiles` | `false` | also run the server on `.py` files. Off by default: the `.py` files of a workspace usually belong to CPython |

The server reads its import paths once, when it starts, so a change of `lython.path` or
`lython.importPaths` restarts it; `Lython: Restart the language server` does it by hand. The
extension is loaded on the first `.ly` file and on the first `.py` file (VS Code cannot make an
activation event conditional), but the server starts only when a `.ly` file is open or
`lython.enablePyFiles` is on — with it off, opening a `.py` file neither starts `lython lsp` nor
reports a missing executable. With it on, the document selector of the client is `lython` and
`python`.

## Build and run

Node 20 or newer, and npm:

```bash
cd editors/vscode
npm ci                     # the committed package-lock.json pins the dependencies
npm run compile        # tsc -p . -> out/extension.js
npx --yes @vscode/vsce package --allow-missing-repository -o lython-lsp.vsix
```

Run it from an editor: open this directory in VS Code and press <kbd>F5</kbd> (the "VS Code
Developers" launch configuration), or install the `.vsix`:

```bash
code --install-extension lython-lsp.vsix
```

or from the editor: *Extensions* → the `...` menu → *Install from VSIX…*.

The extension starts the server on the first `.ly` file, or on the first `.py` file when
`lython.enablePyFiles` is on. Point `lython.path` at the binary you built
(`<tree>/build/build/Debug/bin/lython`), then open a `.ly` file.

## Manual check

1. `lython.path` points at a `lython` that exists, and a `.ly` file is open;
2. an undefined name shows a squiggle (the `textDocument/publishDiagnostics` of the analysis);
3. hovering the name of a `def` shows `Callable[[…], …]` and the docstring of that definition;
4. hovering a use shows the definition of that use (*Go to Definition* jumps to it);
5. editing the file moves the squiggle to the new text (the server analyses the document the client
   sends, not the file on the disk).

If nothing happens, open *Output* → *Lython Language Server*: the client writes there why it could
not start the server (`lython.path` is the first thing to check).