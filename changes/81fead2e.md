---
kind: tooling
area: Tests
ticket: 81fead2e
---
`lython tests --strict` type-checks the examples of the docstrings of a test file with sema and
reports each one it rejects at its own line inside the file: the `^` sits under the expression,
past the `>>> ` / `... ` prompt and the indentation of the line, and an error on a `...`
continuation is reported on that line, not on the `>>>` line the example starts at. A name an
example binds is the one the examples after it read, so a docstring that carries a value from one
example to the next is not rejected.

```sh
./build/build/Debug/bin/lython tests tests/cli/tests/doctest_strict --strict
```

Before: on master the examples of a docstring are not checked at all, so the file collects no
test and the run says nothing of the bad example:

```
no tests found
status=2
```

After:

```
lython tests: tests/cli/tests/doctest_strict/test_doctest_strict.py
File "tests/cli/tests/doctest_strict/test_doctest_strict.py", line 7, in <module>
    |    >>> add("a", "b")
    |        ^^^^^^^^^^^^^
TypeError: expression `add("a", "b")` of type `(str, str) -> int` is not compatible with
expression `add` of type `(int, int) -> int`

1 error(s) in the examples (--strict)
```

A `...` continuation is reported on its own line, and a name an earlier example of the same
docstring bound is read by the ones after it (`tests/cases/doctest/reuse.py`, checked by
`doctest_test`):

```
File "tests/cases/doctest/reuse.py", line 19, in <module>
    |    >>> add(x, "s")
    |        ^^^^^^^^^^^
TypeError: expression `add(x, "s")` of type `(int, str) -> int` is not compatible with
expression `add` of type `(int, int) -> int`
```