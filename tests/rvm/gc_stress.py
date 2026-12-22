# allocation heavy code: forces many collections while values are live in
# registers, upvalues, generators and containers
class Node:
    def __init__(self, value, next_node):
        self.value = value
        self.next = next_node

def build(n):
    head = None
    for i in range(n):
        head = Node([i, str(i), {"k": i}], head)
    return head

def length(node):
    count = 0
    while node is not None:
        count += 1
        node = node.next
    return count

keep = build(20000)
garbage = 0
for round_ in range(5):
    tmp = build(10000)
    garbage += length(tmp)
print(length(keep), garbage, keep.value[1], keep.next.value[2]["k"])

def make_counters(n):
    counters = []
    for i in range(n):
        def make(start):
            state = [start]
            def inc():
                state[0] += 1
                return state[0]
            return inc
        counters.append(make(i))
    return counters

counters = make_counters(5000)
junk = [[j] * 10 for j in range(20000)]
total = 0
for c in counters:
    total += c()
print(total, len(junk))

def gen_objects(n):
    held = {"items": []}
    for i in range(n):
        item = ("item", i, [i] * 3)
        held["items"].append(item)
        if len(held["items"]) > 100:
            held["items"] = held["items"][-10:]
        yield item

checksum = 0
for t in gen_objects(60000):
    checksum += t[2][0] % 7
print(checksum)

cycle = []
for i in range(30000):
    a = {"self": None, "i": i}
    a["self"] = a
    cycle.append(a) if i % 1000 == 0 else None
print(len(cycle), cycle[-1]["self"]["i"])

strings = set()
for i in range(50000):
    s = "s" + str(i % 500)
    strings.add(s)
print(len(strings), "s42" in strings)

def outer_gen():
    captured = [1, 2, 3]
    def reader():
        return sum(captured)
    yield reader
    captured.append(4)
    yield reader

g = outer_gen()
first = next(g)
waste = [list(range(10)) for _ in range(30000)]
print(first(), next(g)(), len(waste))
