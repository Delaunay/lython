# the reprs and classes of the builtin methods: method_descriptor (<method 'upper' of 'str'
# objects>), wrapper_descriptor for the type slots (<slot wrapper '__init__' of 'object'
# objects>), bound: builtin_function_or_method and method-wrapper
def show(value):
    text = repr(value)
    at = text.find(" at 0x")
    if at >= 0:
        text = text[:at] + text[text.index(">", at):]
    print(text, type(value).__name__)


class C:
    def m(self):
        return 1


for value in [
    len, print, abs,
    str.upper, "a".upper, list.append, [].append, dict.get, {}.get, dict.keys,
    object.__init__, object().__init__, C.__init__, C().__init__, list.__init__,
    int.__add__, (1).__add__, int.__radd__, float.__mul__, (1.5).__neg__,
    str.__len__, "a".__len__, [].__len__, list.__getitem__, [].__getitem__, tuple.__getitem__,
    dict.__getitem__, {}.__getitem__, dict.__contains__, set.__contains__, str.__contains__,
    list.__reversed__, [].__reversed__, list.__iadd__, int.__hash__, (1).__hash__, int.__repr__,
    str.__eq__, str.__lt__, int.__bool__, int.__index__,
    range.__iter__, range(3).__len__, range.__reversed__,
    type(iter([])).__next__, iter([]).__next__, type(iter([])).__length_hint__, iter([]).__length_hint__,
    int.from_bytes, int.bit_length, (5).bit_length, float.fromhex, float.is_integer,
    BaseException.__init__, ValueError("x").__init__,
    int.__new__, list.__new__,
]:
    show(value)

print(str.upper.__name__, str.upper.__qualname__, "a".upper.__qualname__, len.__qualname__)
print(object.__init__.__qualname__, (1).__add__.__qualname__, "a".upper.__self__, (1).__add__.__self__)
print(str.upper.__objclass__, int.__add__.__objclass__, list.append.__objclass__)
print(type(str.upper) is type(list.append), type("a".upper) is type(len), type(int.__add__) is type(object.__init__))
print(type((1).__add__) is type([].__len__), isinstance([].__len__, type((1).__add__)))
for cls in (type(str.upper), type(int.__add__), type((1).__add__), type(len)):
    print(cls, cls.__name__)
print(str.upper("abc"), int.__add__(1, 2), list.__len__([1, 2]), object.__init__(C()))
