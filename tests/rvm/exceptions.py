def risky(n):
    if n == 0:
        raise ValueError("zero")
    if n == 1:
        raise KeyError("one")
    return 10 // n

for n in [0, 1, 2]:
    try:
        r = risky(n)
    except ValueError as e:
        print("value error", e)
    except (KeyError, IndexError) as e:
        print("lookup", repr(e), type(e).__name__)
    else:
        print("ok", r)
    finally:
        print("finally", n)

try:
    1 / 0
except ZeroDivisionError as e:
    print("caught", e)

try:
    [][1]
except IndexError as e:
    print("index", e)

try:
    {}["missing"]
except KeyError as e:
    print("key", e)

try:
    undefined_name
except NameError as e:
    print("name", e)

try:
    "a" + 1
except TypeError as e:
    print("type", e)

try:
    None.attr
except AttributeError as e:
    print("attr", e)

class MyError(Exception):
    def __init__(self, code):
        message = f"code {code}"
        super().__init__(message)
        self.code = code

try:
    raise MyError(42)
except Exception as e:
    print(e, e.code, isinstance(e, MyError), e.args)

def finally_return():
    try:
        return "try"
    except ZeroDivisionError:
        pass
    finally:
        print("cleanup runs")

print(finally_return())

def finally_override():
    try:
        return 1
    except ZeroDivisionError:
        pass
    finally:
        return 2

print(finally_override())

def loop_with_finally():
    out = []
    for i in range(5):
        try:
            if i == 1:
                continue
            if i == 3:
                break
            out.append(i)
        except ZeroDivisionError:
            pass
        finally:
            out.append("f")
    return out

print(loop_with_finally())

def reraise():
    try:
        raise ValueError("inner")
    except ValueError:
        print("handling")
        raise

try:
    reraise()
except ValueError as e:
    print("reraised", e)

try:
    try:
        raise TypeError("t")
    except ZeroDivisionError:
        pass
    finally:
        print("inner finally")
except TypeError:
    print("outer caught")

def nested_handlers():
    try:
        try:
            raise KeyError("k")
        except ValueError:
            print("wrong")
    except KeyError:
        return "right"

print(nested_handlers())

try:
    raise RuntimeError("cause") from ValueError("origin")
except RuntimeError as e:
    print(e, repr(e.__cause__))

try:
    assert 1 == 2, "math is broken"
except AssertionError as e:
    print("assert", e)

try:
    int("abc")
except ValueError as e:
    print(e)

try:
    a, b = [1, 2, 3]
except ValueError as e:
    print(e)

def deep(n):
    if n == 0:
        raise IndexError("bottom")
    return deep(n - 1)

try:
    deep(50)
except IndexError as e:
    print("deep", e)

class Resource:
    def __init__(self, name):
        self.name = name

    def __enter__(self):
        print("enter", self.name)
        return self

    def __exit__(self, kind, value, tb):
        print("exit", self.name, kind.__name__ if kind else None)
        return kind is KeyError

with Resource("a") as r, Resource("b"):
    print("body", r.name)

with Resource("swallow"):
    raise KeyError("ignored")
print("after swallow")

try:
    with Resource("propagate"):
        raise ValueError("kept")
except ValueError as e:
    print("propagated", e)

def with_return():
    with Resource("ret"):
        return "returned"

print(with_return())

for i in range(3):
    with Resource(str(i)):
        if i == 1:
            break
print("loop done")

try:
    raise Exception
except Exception as e:
    print("bare class", repr(e))

e = StopIteration(5)
print(e.value, isinstance(e, Exception))


# a bare raise in a function called by an except block re-raises the handled exception
def reraise_handled():
    raise


try:
    try:
        raise KeyError("handled")
    except KeyError:
        reraise_handled()
except KeyError as e:
    print("re-raised", repr(e))
try:
    reraise_handled()
except RuntimeError as e:
    print(e)
