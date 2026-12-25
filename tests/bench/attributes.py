# instance and class attribute reads / writes
class Point:
    scale = 2

    def __init__(self, x, y):
        self.x = x
        self.y = y


p = Point(1, 2)
total = 0
for i in range(1000000):
    p.x = i
    total += p.x + p.y * p.scale
    p.y = p.x - p.y
print(total, p.x, p.y)
