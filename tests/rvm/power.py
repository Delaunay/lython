# ** and pow() like CPython 3.12: float overflow, zero to a negative power, complex results
import math


def t(f):
    try:
        print(repr(f()))
    except Exception as e:
        print(type(e).__name__, e, e.args)


inf = float("inf")
nan = float("nan")

# float overflow: OverflowError(34, 'Numerical result out of range')
t(lambda: 2.0 ** 10000)
t(lambda: 10.0 ** 400)
t(lambda: (-10.0) ** 401)
t(lambda: 2 ** 10000.0)
t(lambda: 1.5 ** 2000)
t(lambda: 1.0000001 ** 1e12)
t(lambda: pow(2.0, 10000))
t(lambda: (2.0).__pow__(10000))
t(lambda: (2.0).__rpow__(10000))
x = 3.0
try:
    x **= 1000
except OverflowError as e:
    print("ipow", e)
t(lambda: 2.0 ** -10000)
t(lambda: (-2.0) ** -10001)
t(lambda: 10 ** -400)

# zero to a negative power
t(lambda: 0.0 ** -1)
t(lambda: 0 ** -1)
t(lambda: 0 ** -1.0)
t(lambda: 0.0 ** -1.5)
t(lambda: (-0.0) ** -1)
t(lambda: (-0.0) ** 3)
t(lambda: 0.0 ** 0)

# int ** negative int is a float
t(lambda: 2 ** -1)
t(lambda: (-2) ** -3)
t(lambda: (10 ** 30) ** -1)
t(lambda: (10 ** 400) ** -1)

# negative base, fractional exponent: complex
t(lambda: (-8.0) ** (1 / 3))
t(lambda: (-8) ** 0.5)
t(lambda: (-1.0) ** 0.5)
t(lambda: (-2.0) ** 0.5)
t(lambda: (-1e200) ** 1.5)
t(lambda: (-2.0) ** 3.0)

# special values
t(lambda: inf ** 2)
t(lambda: (-inf) ** 3)
t(lambda: (-inf) ** 2)
t(lambda: (-inf) ** -3)
t(lambda: (-inf) ** 0.5)
t(lambda: 2.0 ** inf)
t(lambda: 0.5 ** inf)
t(lambda: 2.0 ** -inf)
t(lambda: (-1.0) ** inf)
t(lambda: nan ** 0)
t(lambda: 1.0 ** nan)
t(lambda: nan ** 2)
t(lambda: 2.0 ** nan)

# complex
t(lambda: (2 + 0j) ** 10000)
t(lambda: (1e200 + 0j) ** 2)
t(lambda: complex(inf, 0) ** 0.5)
t(lambda: complex(inf, 0) ** 2)
t(lambda: 0j ** -1)
t(lambda: (1 + 1j) ** 2)

# math.pow
t(lambda: math.pow(2.0, 10000))
t(lambda: math.pow(2, 10000))
t(lambda: math.pow(0.0, -1))
t(lambda: math.pow(-8.0, 1 / 3))
t(lambda: math.pow(-2.0, 3))
t(lambda: math.pow(inf, -3))
t(lambda: math.pow(-inf, 3))
t(lambda: math.pow(-inf, 0.5))
t(lambda: math.pow(0.5, -inf))
t(lambda: math.pow(-1, inf))
t(lambda: math.pow(nan, 0))
t(lambda: math.pow(1, nan))
t(lambda: math.pow(2, 0.5))

# pow with a modulus
t(lambda: pow(2, 3, 5))
t(lambda: pow(2, 3, -5))
t(lambda: pow(-2, 3, 5))
t(lambda: pow(3, -1, 7))
t(lambda: pow(3, -1, -7))
t(lambda: pow(5, -2, 7))
t(lambda: pow(2, -1, 4))
t(lambda: pow(2, -1, 1))
t(lambda: pow(10 ** 30, -1, 7))
t(lambda: pow(7, 10 ** 20, 10 ** 9 + 7))
t(lambda: pow(True, 2, 3))
t(lambda: pow(2, 3, 0))
t(lambda: pow(2, 3, 5.0))
t(lambda: pow(2.0, 3, 5))
t(lambda: pow(2.0, 3, None))
