# unicode case mapping and character classes
words = ["straße", "émile zola", "ἀρετή", "привет мир", "Ωμέγα", "ÉCOLE", "中文", "١٢٣", "über alles"]
for w in words:
    print(w.upper(), w.lower(), w.capitalize(), w.title())
    print(w.isalpha(), w.isupper(), w.islower(), w.isdigit(), w.isspace(), w.isalnum())
print("  ".isspace(), "ß".isupper(), "ß".islower())

# the tables of python (not the locale of the host): full case mapping, title case, numbers
print("ﬁne ŉ İ".upper(), "İ".lower() == "i\u0307", "ǅa ǆB".title(), "ǆemal".capitalize(), "ǅa".istitle())
print("²".isdigit(), "²".isdecimal(), "½".isnumeric(), "½".isdigit(), "٣".isdecimal(), "ͅx aͅb".title())
print("ᾳ".upper(), "ᾳ".title(), "ΐ".upper(), "\u0085".isspace(), "\u00a0".isprintable())
