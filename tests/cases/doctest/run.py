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
    """An expected exception whose type is not the one raised.

    >>> 1 / 0
    Traceback (most recent call last):
      ...
    ValueError: division by zero
    """


def unexpected_exception():
    """An example that raises and expects nothing.

    >>> 1 / 0
    """


def raises_after_output():
    """An example that writes and then raises: the output written before it is not the expected
    output, the exception is the failure.

    >>> before()
    before
    """


def ellipsis_middle():
    """`...` between two pieces of the expected output.

    >>> print([1, 2, 3, 4])  # doctest: +ELLIPSIS
    [1, ..., 4]

    >>> print('axxbyyc')  # doctest: +ELLIPSIS
    a...b...c

    >>> print('axbxb')  # doctest: +ELLIPSIS
    a...b
    """


def ellipsis_and_spacing():
    """+ELLIPSIS together with +NORMALIZE_WHITESPACE.

    >>> print('a  b  c')  # doctest: +ELLIPSIS, +NORMALIZE_WHITESPACE
    a b ...
    """


def broken():
    """An example that does not compile.

    >>> 1 +
    2
    """

def ellipsis_rejected():
    """Wildcards that do not match: the expected output must not be relaxed into something the
    example did not write.

    >>> print('aaa')  # doctest: +ELLIPSIS
    aa...aa

    >>> print('abab')  # doctest: +ELLIPSIS
    ab

    >>> print('aba')  # doctest: +ELLIPSIS
    a

    >>> print('axy')  # doctest: +ELLIPSIS
    a...xy...y

    >>> print('abc')  # doctest: +ELLIPSIS
    a...d

    >>> print('axxbyyc')  # doctest: +ELLIPSIS
    a...q...c
    """


def ellipsis_four_dots():
    """A run of four dots is a wildcard and a dot: python splits `a....b` into the pieces `a` and
    `.b`, so the example must write `a` then anything then `.b`.

    >>> print('ax.b')  # doctest: +ELLIPSIS
    a....b
    """
