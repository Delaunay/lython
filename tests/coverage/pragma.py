def kept():
    return 1


def ignored():  # pragma: no cover
    return 2


class Skipped:  # pragma: no cover
    def method(self):
        return 3


print(kept())
