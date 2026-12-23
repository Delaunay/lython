# newlines inside the replacement fields of f-strings
x = 3
items = [1, 2]
print(f"""{
    x + 1
}""")
print(f"{
x * 2
}|{x:>{
    4
}}|")
print(f'''a {x
   !r} b {items[
0]:03d} c''')
print(f"{[i
      for i in items]}")
print(f"""{x =
}""")
