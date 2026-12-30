# the doctest runner fixtures: the examples of these docstrings are run by the VM
# (src/doctest/runner.cpp), they must pass.

"""The examples of a module.

>>> add(2, 3)
5

>>> total = add(20, 22)
>>> total
42

>>> print()
<BLANKLINE>
"""


def add(a, b):
    """Adds two numbers.

    >>> add(2, 3)
    5
    """
    return a + b


def loop():
    """An example over several lines.

    >>> for i in range(3):
    ...     print(i)
    0
    1
    2
    """


def skipped():
    """An example that is never run.

    # doctest: +SKIP

    >>> this_name_does_not_exist()
    """


def ellipsis():
    """An expected output with `...` in it.

    >>> print('a' * 10)  # doctest: +ELLIPSIS
    a...
    """


def spaced():
    """An expected output compared with +NORMALIZE_WHITESPACE.

    >>> print('a  b')  # doctest: +NORMALIZE_WHITESPACE
    a b
    """


def raises():
    """An expected exception.

    >>> int('bad')
    Traceback (most recent call last):
      ...
    ValueError: invalid literal for int() with base 10: 'bad'
    """


def wrong_exception():
    """An expected exception that is not the one raised.

    >>> 1 / 0
    Traceback (most recent call last):
      ...
    ValueError: nope
    """


def broken():
    """An example that does not compile.

    >>> 1 +
    2
    """