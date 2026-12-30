# sequence * count: the count is an int or has __index__, the other errors are
# "can't multiply sequence by non-int", a *= b and ** have their own messages
from typing import Any


class I:
    def __index__(self):
        return 2


class N:
    pass


class Big:
    def __index__(self):
        return 2 ** 100


class Bad:
    def __index__(self):
        return 'x'


class R:
    def __rmul__(self, other):
        return 'R.__rmul__'


class J(int):
    pass


class F(float):
    pass


class S(str):
    pass


def name(v):
    return type(v).__name__ if isinstance(v, (I, N)) else repr(v)


def seqs():
    return ['a', b'a', [1], (1,)]


others = ['b', b'b', [1], (1,), 2.0, None, 1j, N(), I(), True, 2, {1: 2}, {1}, J(3), S('s')]
for k in range(4):
    for o in others:
        for left in (True, False):
            s = seqs()[k]
            a, b = (s, o) if left else (o, s)
            try:
                print(name(a), '*', name(b), '=', a * b)
            except TypeError as e:
                print(name(a), '*', name(b), 'TypeError', e)
            x: Any = a  # the sequence is repeated by a value of any type (`x *= b`)
            try:
                x *= b
                print(name(a), '*=', name(b), '=', x)
            except TypeError as e:
                print(name(a), '*=', name(b), 'TypeError', e)

# __index__ results
for v in [Big(), Bad(), 2 ** 100, J(2), True, -1]:
    for s in seqs():
        for form in range(3):
            try:
                if form == 0:
                    print(s * v)
                elif form == 1:
                    print(v * s)
                else:
                    x: Any = s  # the same: the count is of any type (`x *= v`)
                    x *= v
                    print(x)
            except (TypeError, OverflowError) as e:
                print(type(e).__name__, e)

# list *= count is in place, b.__rmul__ comes first
x = [1, 2]
y = x
x *= I()
print(x, y, x is y)
x *= R()
print(x, y)
print([1] * R(), R.__rmul__(R(), 1))

# types with python sequence slots never repeat the right operand of *=
for a in [range(2), {}.keys(), {}.values(), int, 1j, len, J(2), F(2.0), J.__dict__, slice(1), ..., frozenset(),
          (x for x in []), 3, 2.5, None]:
    for b in ['a', [1]]:
        x = a
        try:
            x *= b
            print('ok', x)
        except TypeError as e:
            print(e)

# the unsupported operand messages of the binary operators and their augmented form
cases = [(None, 2), ('a', 2), ([1], None), (2, 'a'), (1.5, []), ((1,), (1,)), ({1}, 'a'), (J(2), None), (None, J(2))]
for a, b in cases:
    try:
        print('+', a + b)
    except TypeError as e:
        print('+', e)
    x = a
    try:
        x += b
        print('+=', x)
    except TypeError as e:
        print('+=', e)
    try:
        print('-', a - b)
    except TypeError as e:
        print('-', e)
    x = a
    try:
        x -= b
        print('-=', x)
    except TypeError as e:
        print('-=', e)
    try:
        print('*', a * b)
    except TypeError as e:
        print('*', e)
    x = a
    try:
        x *= b
        print('*=', x)
    except TypeError as e:
        print('*=', e)
    try:
        print('/', a / b)
    except TypeError as e:
        print('/', e)
    x = a
    try:
        x /= b
        print('/=', x)
    except TypeError as e:
        print('/=', e)
    try:
        print('//', a // b)
    except TypeError as e:
        print('//', e)
    x = a
    try:
        x //= b
        print('//=', x)
    except TypeError as e:
        print('//=', e)
    try:
        print('%', a % b)
    except TypeError as e:
        print('%', e)
    x = a
    try:
        x %= b
        print('%=', x)
    except TypeError as e:
        print('%=', e)
    try:
        print('**', a ** b)
    except TypeError as e:
        print('**', e)
    x = a
    try:
        x **= b
        print('**=', x)
    except TypeError as e:
        print('**=', e)
    try:
        print('<<', a << b)
    except TypeError as e:
        print('<<', e)
    x = a
    try:
        x <<= b
        print('<<=', x)
    except TypeError as e:
        print('<<=', e)
    try:
        print('>>', a >> b)
    except TypeError as e:
        print('>>', e)
    x = a
    try:
        x >>= b
        print('>>=', x)
    except TypeError as e:
        print('>>=', e)
    try:
        print('&', a & b)
    except TypeError as e:
        print('&', e)
    x = a
    try:
        x &= b
        print('&=', x)
    except TypeError as e:
        print('&=', e)
    try:
        print('|', a | b)
    except TypeError as e:
        print('|', e)
    x = a
    try:
        x |= b
        print('|=', x)
    except TypeError as e:
        print('|=', e)
    try:
        print('^', a ^ b)
    except TypeError as e:
        print('^', e)
    x = a
    try:
        x ^= b
        print('^=', x)
    except TypeError as e:
        print('^=', e)
    try:
        print('@', a @ b)
    except TypeError as e:
        print('@', e)
    x = a
    try:
        x @= b
        print('@=', x)
    except TypeError as e:
        print('@=', e)
try:
    pow(None, 2)
except TypeError as e:
    print(e)
