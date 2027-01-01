# the fixture of `lython tests`: a file whose every example is `# doctest: +SKIP` is skipped,
# and the run does not fail because of it

"""A block that is skipped.

>>> 1 + 1  # doctest: +SKIP
"""


def test_ok() -> None:
    assert True
