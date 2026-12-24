# the dunder methods of range, the dict views, mappingproxy and the container operators
r = range(1, 10, 2)
print(r.__len__(), list(r.__iter__()), r.__getitem__(1), r.__getitem__(slice(1, 3)), r.__contains__(3), r.__contains__(4))
print(list(r.__reversed__()), r.__bool__(), range(0).__bool__(), r.__eq__(range(1, 11, 2)), r.__ne__(r))
print(r.__lt__(r), r.__eq__(1), r.__hash__() == hash(range(1, 11, 2)), r.__repr__(), type(r.__reversed__()).__name__)
print(range.__len__(r), range.__getitem__(r, -1), range.__contains__(r, 9))
big = range(10**20)
print(big.__getitem__(-1), big.__contains__(5), type(big.__iter__()).__name__, big.__bool__())
try:
    big.__len__()
except OverflowError as e:
    print("OverflowError", e)
try:
    r.__getitem__(10)
except IndexError as e:
    print("IndexError", e)
for name in ("__len__", "__iter__", "__getitem__", "__contains__", "__reversed__", "__bool__", "__hash__"):
    print(name, hasattr(range, name), hasattr(r, name))

d = {"a": 1, "b": 2}
k, v, i = d.keys(), d.values(), d.items()
print(k.__len__(), list(k.__iter__()), k.__contains__("a"), list(k.__reversed__()), k.__repr__())
print(v.__len__(), list(v.__iter__()), list(v.__reversed__()), v.__repr__(), hasattr(v, "__contains__"))
print(i.__len__(), i.__contains__(("a", 1)), list(i.__reversed__()), i.__repr__())
print(k.__and__({"a"}), sorted(k.__or__(["c"])), k.__sub__({"a"}), sorted(k.__xor__({"a", "c"})), k.__rsub__({"a", "z"}))
print(k.__eq__(k), k.__eq__({"a", "b"}), k.__ne__(d.keys()), k.__eq__(["a", "b"]), i.__eq__({("a", 1), ("b", 2)}))
print(i.__and__({("a", 1)}), k.__ror__({"a"}) == {"a", "b"})

print(list.__reversed__([1, 2, 3]).__next__(), list(dict.__reversed__(d)), type([].__reversed__()).__name__)
print(type(d.__reversed__()).__name__, list(d.__reversed__()))
lst = [1]
print(lst.__iadd__([2]) is lst, lst, lst.__imul__(2), lst.__iadd__((3,)))
for bad in (lambda: lst.__iadd__(1), lambda: lst.__imul__("x"), lambda: d.__ior__(1)):
    try:
        bad()
    except TypeError as e:
        print("TypeError", e)

s = {1, 2}
print(s.__and__({2}), sorted(s.__or__({3})), s.__sub__({1}), sorted(s.__xor__({2, 3})), s.__and__([2]), s.__rand__({1}))
print(s.__ior__({3}) is s, sorted(s), sorted(s.__iand__({1, 3})), s.__isub__({1}), sorted(s.__ixor__({4})), s.__ior__([5]))
print(sorted(frozenset({1}).__or__({2})), hasattr(frozenset(), "__ior__"), frozenset({1, 2}).__sub__({1}))
print(d.__or__({"c": 3}), d.__ror__({"z": 0}), d.__or__(1), d.__ior__({"c": 3}) is d, d)
s = {1}
s |= {2}
s &= {2, 3}
lst = [1]
lst += [2]
lst *= 2
print(s, lst)


class C:
    x = 1


p = C.__dict__
print(p.__len__() > 0, "x" in list(p.__iter__()), p.__contains__("x"), p.__getitem__("x"), p.__eq__(dict(p)), p.__ne__(1))
print(list(p.__reversed__())[-1] == list(p)[-1], p.__repr__().startswith("mappingproxy({"))

# dict |= takes the arguments of dict.update
d = {"a": 1}
d |= [("b", 2)]
d |= {"c": 3}.items()
print(d)
try:
    d |= 1
except TypeError as e:
    print("TypeError", e)
