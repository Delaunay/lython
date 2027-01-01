# the fixture of `lython tests`: a file inside a package. Its doctest id carries the dotted module
# name of the package (`pkg.sub.mod`), the VM binds the file to its own name (`mod`).

"""The module of the package fixture.

>>> add(1, 2)
3
"""


class C:
    """A class of the module.

    >>> C.m(2, 3)
    5
    """

    @staticmethod
    def m(a: int, b: int) -> int:
        """Adds two numbers.

        >>> C.m(3, 4)
        7
        """
        return a + b


def add(a: int, b: int) -> int:
    return a + b


def test_name() -> None:
    assert __name__ == "mod"
