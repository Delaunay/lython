Nested doctest blocks
=====================

An indented block, as python's doctest reads a .rst file:

    >>> 1 + 1
    2

    >>> for i in range(2):
    ...     print(i)
    0
    1

A line at column 0 that is neither a `>>>`, a `...` nor a blank line ends the block.

And a second one, at the top level:

>>> 'a' + 'b'
'ab'