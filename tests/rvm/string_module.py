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


# a custom pattern: the placeholders are the digits between two @
class At(Template):
    pattern = r'@(?P<named>\d+)@'


print(At("a@1@b@2@c").substitute({"1": "one", "2": "two"}))
print(At("a@1@b@2@c").get_identifiers())
print(At.pattern)

# idpattern and braceidpattern of a subclass, flags
class Dashes(Template):
    delimiter = "#"
    idpattern = r"(?a:_?[_a-z]+(?:-[a-z]+)*)"
    braceidpattern = r"(?a:_?[a-z]+)"


print(Dashes("#foo-bar and ${baz} and #qux").get_identifiers())
print(Dashes("#foo-bar").safe_substitute())


# flags: the pattern of a subclass is compiled with cls.flags | re.VERBOSE
class NoFlags(Template):
    delimiter = "$"
    flags = 0


print(NoFlags("$Foo ${BAR}").get_identifiers())

# a braced identifier may be a non-ASCII letter (the ?a local flag of idpattern)
print(Template("${é} and $é").get_identifiers())
print(Template("${é} and $é").safe_substitute({"é": "accent"}))

# a group of the pattern that is not one of the four
class Weird(Template):
    pattern = r"\$(?:(?P<named>(?a:[_a-z]+))|(?P<other>x))"


print(Weird("$a x $b").get_identifiers())
try:
    Weird("$a x").safe_substitute()
except ValueError as e:
    print("ValueError:", e)

# the invalid group of a custom pattern, and the line / column of _invalid
class Multi(Template):
    pattern = r"\$(?:(?P<escaped>\$)|(?P<named>(?a:[_a-z]+))|(?P<braced>[0-9]+)|(?P<invalid>[*]+))"


print(Multi("$a $1 $b ${2} $*").get_identifiers())
try:
    Multi("a\n$*").substitute()
except ValueError as e:
    print("ValueError:", e)

# the delimiter is escaped: it may be several characters, and a regex character
class Hash(Template):
    delimiter = "##"


print(Hash("##a #### ##{a}").substitute(a="A"))
print(Hash("##a #### ##{a}").get_identifiers())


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
