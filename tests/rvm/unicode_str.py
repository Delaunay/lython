# unicode case mapping and character classes
words = ["straße", "émile zola", "ἀρετή", "привет мир", "Ωμέγα", "ÉCOLE", "中文", "١٢٣", "über alles"]
for w in words:
    print(w.upper(), w.lower(), w.capitalize(), w.title())
    print(w.isalpha(), w.isupper(), w.islower(), w.isdigit(), w.isspace(), w.isalnum())
print("  ".isspace(), "ß".isupper(), "ß".islower())
