print(hash(3.5), hash(-1.5), hash(0.1), hash(-1), hash(2**61), hash(2**61 - 1), hash(-2**64), hash(1e300), hash(float("inf")), hash(-0.0))
print(hash(1+2j), hash(1.5j), hash(10**20) == hash(1e20), hash(1.0) == hash(1), hash(True), hash(2**100 + 7) == hash(float(2**100)) + 7)
class H:
    def __hash__(self): return -1
class B:
    def __hash__(self): return 2**62
print(hash(H()), hash(B()))
