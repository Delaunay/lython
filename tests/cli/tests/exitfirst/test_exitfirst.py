# the fixtures of `lython tests`: plain lython programs, no case header

def test_ok() -> None:
    assert True


def test_fails() -> None:
    assert 1 == 2


def test_after() -> None:
    assert True