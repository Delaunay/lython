import string
from string import Template, Formatter

print(string.ascii_letters, string.ascii_lowercase, string.ascii_uppercase)
print(string.digits, string.hexdigits, string.octdigits, repr(string.whitespace))
print(string.punctuation, len(string.printable))
print(string.capwords("hello   big  world "), string.capwords("a-b-c", "-"))

t = Template("$who likes $what, ${who}s cost $$10")
print(t.substitute(who="tim", what="kung pao"), t.substitute({"who": "a", "what": "b"}, what="c"))
print(t.safe_substitute(who="tim"), t.get_identifiers(), t.is_valid(), t.template)
try:
    t.substitute(who="x")
except KeyError as e:
    print("KeyError:", e)
bad = Template("cost $ 10\n and $")
print(bad.safe_substitute(), bad.is_valid())
try:
    bad.substitute()
except ValueError as e:
    print("ValueError:", e)


class Percent(Template):
    delimiter = "%"


print(Percent("%name is %%done, %{name}x").substitute(name="job"))

f = Formatter()
print(f.format("{0} {1!r} {name:>6} {x[1]} {o.real}", "a", "b", name="n", x=[0, 1], o=3))
print(f.format("{:{width}.{prec}f}|{{}}", 3.14159, width=8, prec=2))
print(list(f.parse("a{0}b{x!r:>3}c{{d}}")))


class Upper(Formatter):
    def format_field(self, value, spec):
        return str(value).upper()

    def get_value(self, key, args, kwargs):
        if isinstance(key, str) and key not in kwargs:
            return "<" + key + ">"
        return super().get_value(key, args, kwargs)


print(Upper().format("{a} and {0} and {missing}", "x", a="y"))
try:
    f.format("{0}")
except IndexError as e:
    print("IndexError:", e)
