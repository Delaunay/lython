# method calls on an instance: obj.method(args)
class Counter:
    def __init__(self):
        self.n = 0

    def add(self, k):
        self.n += k

    def get(self):
        return self.n


c = Counter()
for i in range(1000000):
    c.add(i)
    c.add(c.get() & 1)
print(c.get())
