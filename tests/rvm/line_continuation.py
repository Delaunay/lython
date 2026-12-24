# explicit line joining: a backslash at the end of a line joins it with the next one,
# the indentation of the continuation lines does not matter
total = 1 + \
    2 + \
        3
print(total)

def scale(x, y):
    if x > 0 and \
y > 0:
        return x * \
               y
    return 0

print(scale(3, 4), scale(-1, 2))

# inside brackets, with an empty line after the last backslash
values = [1, \
          2, 3] \

print(values)

# strings: the backslash newline is removed from the literal, adjacent strings are joined
text = 'a\
b' + "c" \
     "d"
print(text)

# a line with only white space and a backslash gives the indentation of the next line
for i in range(3):
    \
  total += i
    print(total)

# comments do not continue lines \
print("done")
