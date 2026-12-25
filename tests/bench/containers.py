# list and dict operations
d = {}
lst = []
for i in range(300000):
    key = i % 1000
    d[key] = d.get(key, 0) + i
    lst.append(i)
    if len(lst) > 100:
        lst.pop()
total = 0
for k in d:
    total += d[k]
for i in range(200000):
    total += lst[i % 100]
words = {}
for i in range(200000):
    w = "w" + str(i % 500)
    if w in words:
        words[w] += 1
    else:
        words[w] = 1
print(total, len(d), len(words), sorted(words.values())[:3])
