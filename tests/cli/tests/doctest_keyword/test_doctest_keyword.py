# the fixture of `lython tests`: -k doctest selects the examples and none of the tests

"""The module of the -k fixture.

>>> 1 + 1
2
"""


def test_not_selected() -> None:
    assert True