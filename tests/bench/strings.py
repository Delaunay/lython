# string building: concatenation, join, f-strings, methods
parts = []
s = ""
for i in range(200000):
    parts.append(f"{i}:{i * 2}")
    if i % 1000 == 0:
        s += str(i)
text = ",".join(parts)
upper = text.upper()
count = 0
for piece in text.split(","):
    if piece.startswith("1"):
        count += 1
print(len(text), len(upper), len(s), count)
