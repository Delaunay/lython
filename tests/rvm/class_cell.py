

class A:
    def f(self, x):
        return "A.f(" + str(x) + ")"

    @classmethod
    def c(cls):
        return "A.c " + cls.__name__


class B(A):
    def f(self, x):
        def inner(me, y):
            return super().f(y)

        return "B " + inner(self, x)

    def g(self):
        def outer(me):
            def deep(me2):
                return super().f("deep")

            return deep(me)

        return outer(self)

    def h(self):
        # lambda with an argument
        k = lambda me: super().f("lambda")
        return k(self)

    def who(self):
        return __class__

    def who_nested(self):
        def inner():
            return __class__.__name__

        return inner()

    @classmethod
    def c(cls):
        def inner(k):
            return super().c()

        return "B " + inner(cls)


class C(B):
    pass


print(B().f(1))
print(B().g())
print(B().h())
print(B().who().__name__, C().who().__name__)
print(C().who_nested())
print(C.c())
print("__classcell__" in B.__dict__)


# decorated methods keep the cell of their class
def deco(fn):

    def wrapper(*args):
        return "deco " + fn(*args)

    return wrapper


class D(A):
    @deco
    def f(self, x):
        return super().f(x)

    @property
    def p(self):
        return super().f("p")

    @staticmethod
    def s(obj):
        return super(D, obj).f("s")


print(D().f(2), D().p, D.s(D()))


# errors
class E(A):
    def no_args(self):
        def inner():
            return super().f(1)

        return inner()

    def wrong_obj(self):
        def inner(x):
            return super().f(1)

        return inner(42)

    early = None

    def before(self):
        return __class__


try:
    E().no_args()
except RuntimeError as e:
    print("RuntimeError", e)
try:
    E().wrong_obj()
except TypeError as e:
    print("TypeError", e)


def free_function(self):
    return super().f(1)


try:
    free_function(A())
except RuntimeError as e:
    print("RuntimeError", e)


class F:
    def m(self):
        return __class__

    print("body", m.__name__)
    try:
        m(None)
    except NameError as e:
        print("NameError", e)


print(F().m().__name__)


# nested classes have their own cell
class Outer:
    def m(self):
        return __class__.__name__

    class Inner:
        def m(self):
            return __class__.__name__

        def n(self):
            def deep():
                return __class__.__name__
            return deep()


print(Outer().m(), Outer.Inner().m(), Outer.Inner().n())


class G(A):
    def f(self, x):
        return super().f(x)

    try:
        f(A(), 1)
    except NameError as e:
        print("NameError", e)


# super() inside a generator of a method
class H(A):
    def gen(self, n):
        def items(me):
            for i in range(n):
                yield super().f(i)

        return list(items(self))


print(H().gen(2))
