---
kind: tooling
area: WebAssembly
ticket: 982aecfc
---
The AST of a piece of code can be read as a JSON document from the wasm bundle and from the
command line: `ly.ast(code)` / `ly.ast_json(code)` in the browser (and in node), an *AST JSON*
button in the playground, and `lython lint --ast-json <file>` (with `--ast-json-pretty` for the
indented form). Every node of the document carries the id the parser gave it, its kind, its range
and the type sema gave it.

```sh
printf 'x: int = 1\nprint(x)\n' > /tmp/x.py
./build/build/Debug/bin/lython lint --ast-json /tmp/x.py
```

Before: `lython lint --ast-json` was not an option and the wasm bundle had no AST entry point
(`ly.format`, `ly.tokens`, `ly.lowered`, `ly.sema`, `ly.disassemble` only).
After: the document above, whose nine nodes hold the ids `1..9`, the kinds `Module`, `AnnAssign`,
`Name`, `Name`, `Constant`, `Expr`, `Call`, `Name`, `Name` and `"type": "int"` on the names.