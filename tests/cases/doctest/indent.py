# the indentation of the examples of a docstring
#
# every docstring here opens with a newline, so its body is indented as a whole and the block
# is dedented by that indentation (python's doctest `_min_indent`): an example's `indent` is
# the indentation of its `>>>` *relative to the docstring*, and the want lines keep the
# indentation they have beyond it.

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