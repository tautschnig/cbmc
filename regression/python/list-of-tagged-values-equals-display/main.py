out = []
for i in range(3):
    out.append(list(range(i)))
assert out == [[], [0], [0, 1]]
ps = [(2, 1), "x"]
ps.pop()
assert ps == [(2, 1)]
assert ps != [(1, 2)]
