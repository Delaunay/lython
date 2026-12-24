# ascii() on reprs longer than the small string buffer
print(ascii("\xed\xa0\x80"))
print(ascii("héllo wörld, a long string with ünïcödé characters"))
print(ascii(["日本語", "テキスト", "a" * 40, "é" * 20]))
print(ascii({"clé": "valeur", "κλειδί": "τιμή"}))
print(ascii("\U0001f600 emoji \U0001f389 party"))
print(ascii("plain ascii text that is longer than fifteen characters"))
print(ascii(12345678901234567890123456789))


class C:
    def __repr__(self):
        return "C(nom='Ünïcode', valeur=" + "é" * 30 + ")"


print(ascii(C()))
print(ascii([C(), C()]))

# !a conversion in f-strings and str.format
s = "ünïcödé " * 5
print(f"{s!a}")
print(f"{[s, s]!a}")
print("{!a}".format(s))
print("{0!a:>80}".format("é" * 20))
x = "日本語のテキスト" * 3
print(f"{x!a:*^120}")

# %a formatting
print("%a" % s)
print("%a and %a" % ("é" * 20, ["ü"] * 10))
print("%80a|" % ("é" * 12,))
print(b"%a" % ("é" * 20,))
print(b"%r|%a" % ("ünïcödé " * 3, ["日本"] * 4))
