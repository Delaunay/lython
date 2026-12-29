# the directives of the doctests
"""One directive per example.

>>> print('a...b')  # doctest: +ELLIPSIS
a...b

>>> print('a   b')  # doctest: +NORMALIZE_WHITESPACE
a b

>>> print('skipped')  # doctest: +SKIP
whatever

>>> int('bad')  # doctest: +IGNORE_EXCEPTION_DETAIL
Traceback (most recent call last):
  ...
ValueError: bad
"""


def block_default():
    """A block level default, it applies to every example of the block.

    # doctest: +SKIP

    >>> print('a')
    a

    >>> print('b')
    b
    """