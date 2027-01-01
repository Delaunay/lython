# the fixture of `lython tests`: -k doctest selects the examples and none of the tests. The name
# of the directory and of the file hold no "doctest": the substring is only in the id of the
# examples, so `-k "not doctest"` runs the test function and `-k doctest` runs the example.

"""The module of the -k fixture.

>>> 1 + 1
2
"""


def test_not_selected() -> None:
    assert True
