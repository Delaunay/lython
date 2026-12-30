# Markdown doctests

A fenced block:

```lython
>>> 1 + 1
2
```

A bare fenced block:

```
>>> 2 * 3
6
```

Not a code block, but still a doctest:

>>> 'a' + 'b'
'ab'

A fenced block indented by four: its examples are dedented by that indentation, and the want
keeps the indentation it has beyond it.

    ```lython
    >>> print('  x')
      x
    ```