# indentation: any width per block (2, 3, 1, 8 spaces), tabs, comments and
# continuation lines at any column
def two(n):
  total = 0
  for i in range(n):
    if i % 2:
      total += i
    else:
      total -= 1
  return total

print(two(6))

class Three:
   def __init__(self, x):
         self.x = x
   def get(self):
    return self.x

print(Three(3).get())

def one(x):
 if x:
  if x > 1:
   if x > 2:
    return 3
 return 0

print(one(5), one(0))

# a dedent closing several blocks at once
def nested(n):
        while n > 0:
                if n == 2:
                        break
                n -= 1
        return n

print(nested(5))

# tabs, used consistently
def tabs(xs):
	out = []
	for x in xs:
		if x:
			out.append(x)
	return out

print(tabs([0, 1, 2]))

# a tab and spaces in the same way on every line of the block
def mixed(x):
	if x:
	    y = x * 2
	    return y
	return -1

print(mixed(4), mixed(0))

# comments, blank lines and continuation lines do not change the indentation
def comments(x):
  # first line of the block
      # deeper comment
  y = [x,
x + 1,
          x + 2]

      
# a comment at the start of the line
  return (y[0] +
   y[2])

print(comments(10))

if True:
    a = {
  'k': 1,
    }
    print(a['k'])
for i in range(2):
   print('loop', i)
try:
  raise ValueError('v')
except ValueError as e:
     print('caught', e)
finally:
	print('finally')
