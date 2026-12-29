# the qualnames of the doctest blocks
"""A module docstring.

>>> print('module')
module
"""


class Widget:
    """A class docstring.

    >>> print('class')
    class
    """

    def method(self):
        """A method docstring.

        >>> print('method')
        method
        """


# the docstrings of the nested blocks are named after the blocks that enclose them
if True:
    def nested():
        """A function inside an `if`.

        >>> print('nested')
        nested
        """