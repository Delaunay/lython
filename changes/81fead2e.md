---
kind: tooling
area: Tests
ticket: 81fead2e
---
`lython tests --strict` reports a docstring example sema rejects at the line of that example
inside the file, and the `^` lands under the expression of the line -- past its `>>> ` /
`... ` prompt -- instead of under the prompt. An error on a `...` continuation is reported on
that line, not on the `>>>` line the example starts at.

```sh
./build/build/Debug/bin/lython tests tests/cli/tests/doctest_strict --strict
```

Before:

```
File ".../test_doctest_strict.py", line 7, in <module>
    |    >>> add("a", "b")
    |        ^^^^^^^^^^^^^
```

with the record of a `...` example reported at the line of its `>>>` and the line of the `>>>`
printed as its source.

After:

```
File ".../test_doctest_strict.py", line 7, in <module>
    |    >>> add("a", "b")
    |        ^^^^^^^^^^^^^
TypeError: expression `add("a", "b")` of type `(str, str) -> int` is not compatible with
expression `add` of type `(int, int) -> int`
```

and an error on `...     total(i, "z")` is reported at the line of that `...` line, with its own
text as the source.