# the doctest extraction fixtures
#
# the `line` of an example is the file line of its `>>>`: the blank line and the comment before
# the first block are what makes that a real check, keep them when editing.

"""A module docstring.

>>> 1 + 1
2
"""


def module_function():
    """A docstring indented by four.

    >>> 1 + 1
    2
    """
    return 2


class Color:
    """A class docstring.

    >>> Color.RED
    <Color.RED: 1>
    """

    RED = "red"

    def name(self):
        """A method docstring, indented by six.

          >>> Color.RED
          <Color.RED: 1>
        """
        return self.RED


# a comment before the block

def commented():
    """The lines of the block.

    # doctest: +SKIP

    >>> print('x')
    x

    >>> print()
    <BLANKLINE>
    """


def multi():
    """An example over several lines.

    >>> for i in range(3):
    ...     print(i)
    0
    1
    2
    """


def directive_on_continuation():
    """A directive on a `...` line (CPython's _find_options scans every source line).

    >>> print(1,
    ...       2)  # doctest: +ELLIPSIS
    1 2
    """


def raises():
    """An expected exception, with its message.

    >>> int('bad')
    Traceback (most recent call last):
      ...
    ValueError: bad
    """


def raises_any_message():
    """An expected exception, any message.

    >>> int('bad')
    Traceback (most recent call last):
      ...
    ValueError
    """