# the fixtures of `lython tests`: plain lython programs, no case header

def test_ok() -> None:
    assert True


def test_undefined() -> None:
    print(undefined_name)