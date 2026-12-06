t = ([0], 1)
x, y = t
x.append(1)
assert t[0] == [0, 1]
ps = [([0], 1)]
for a, b in ps:
    a.append(1)
assert ps[0][0] == [0, 1]
u = ([0], {"k": 1})
m, n = u
n["k"] = 2
assert u[1]["k"] == 2
for v in ([1, 2], [3]):
    assert len(bytes(v)) == len(v)
assert (1, [2]) in [(1, [2]), (3, [4])]
ok = False
try:
    hash(t)
except TypeError:
    ok = True
assert ok
