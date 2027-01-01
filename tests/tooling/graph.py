# the edges of the call graph: a chain main -> h -> g -> f (g calls f twice), the mutual recursion
# a <-> b, and a lattice `top` -> 3 x 5 layers where every function calls the three of the next
# layer: 363 paths but 39 edges, so the search reads each function once, not once per path
def f():
    return 1


def g():
    f()
    f()


def h():
    g()


def main():
    h()


def a(n):
    return b(n)


def b(n):
    return a(n)


def top():
    n1_0()
    n1_1()
    n1_2()


def n1_0():
    n2_0()
    n2_1()
    n2_2()


def n1_1():
    n2_0()
    n2_1()
    n2_2()


def n1_2():
    n2_0()
    n2_1()
    n2_2()


def n2_0():
    n3_0()
    n3_1()
    n3_2()


def n2_1():
    n3_0()
    n3_1()
    n3_2()


def n2_2():
    n3_0()
    n3_1()
    n3_2()


def n3_0():
    n4_0()
    n4_1()
    n4_2()


def n3_1():
    n4_0()
    n4_1()
    n4_2()


def n3_2():
    n4_0()
    n4_1()
    n4_2()


def n4_0():
    n5_0()
    n5_1()
    n5_2()


def n4_1():
    n5_0()
    n5_1()
    n5_2()


def n4_2():
    n5_0()
    n5_1()
    n5_2()


def n5_0():
    return 1


def n5_1():
    return 1


def n5_2():
    return 1
