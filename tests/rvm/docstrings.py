# docstrings: any string literal, alone or followed by statements
def only_doc():
    """only a docstring"""


def raw_doc(x):
    r"""raw \d docstring"""
    return x * 2


def single_quoted():
    'single quoted'
    return 1


def concat_doc():
    """first""" "second"
    return 2


def bytes_first():
    b"bytes are not a docstring"
    return 3


class OnlyDoc:
    """class docstring"""


class Raw:
    r"""raw \n class"""
    x = 4


print(only_doc(), raw_doc(2), single_quoted(), concat_doc(), bytes_first(), Raw.x)
print(type(OnlyDoc()).__name__)
