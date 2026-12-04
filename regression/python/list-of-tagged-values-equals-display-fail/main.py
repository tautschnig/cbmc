out = []
for i in range(3):
    out.append(list(range(i)))
assert out != [[], [0], [0, 1]]
