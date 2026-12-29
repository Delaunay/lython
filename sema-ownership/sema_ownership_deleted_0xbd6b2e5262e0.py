class Point:
    def __init__(self, x: int, y: int = 0):
        self.x = x
        self.y = y
    def get(self) -> int:
        return self.x
def twice(x: int) -> int:
    return x * 2
