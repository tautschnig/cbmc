xs = [1]
xs.extend((2, 3))
assert not (xs == [1, 2, 3])
ys = [1]
ys.extend({4: 5})
assert ys == [1, 4]
k = 0
try:
    ys.extend(3)
except TypeError:
    k = 1
assert k == 1
zs = ["a"]
zs.extend("bc")
assert zs == ["a", "b", "c"]
