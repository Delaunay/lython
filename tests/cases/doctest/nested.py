# the indentation of the doctest blocks
"""A module docstring.

>>> print('module')
module
"""


class Color:
    """A class docstring, indented by four.

    >>> Color.RED
    <Color.RED: 1>
    """

    RED = "red"
    BLUE = "blue"

    def method(self):
        """A method docstring, indented by eight, its `>>>` by ten.

          >>> Color.BLUE
          <Color.BLUE: 2>
        """
        return self.BLUE


# a comment, then a blank line, then the block: the `>>>` of its examples are on lines 24 and 27
def lines():
    """The lines of the block.

    >>> print(1)
    1

    >>> print(2)
    2
    """