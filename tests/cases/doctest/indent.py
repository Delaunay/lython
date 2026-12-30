# the indentation of the examples of a docstring
#
# an example's `indent` is the indentation of its `>>>` in the file (as CPython's doctest), its
# lines are stripped of it and the want keeps the indentation it has beyond it. The last two
# docstrings open with a newline (`opens_with_newline()`, and `deeper_prose()` whose prose is
# indented deeper than its examples): no block-level dedent may strip the want again.

"""A module docstring, indented by four.

    >>> print('  x')
      x
"""


def outer():
    """A docstring indented by four, with an example indented by six.

      >>> print('  x')
        x
    """


def nested():
    """A docstring indented by eight, with an example indented by ten.

          >>> print('  x')
            x
        """

def opens_with_newline():
    """
    >>> print('  x')
      x
      >>> print('  y')
        y
    """


def deeper_prose():
    """
      Intro, indented deeper than the examples.

    >>> print('  x')
      x
    """
