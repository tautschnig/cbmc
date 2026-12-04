xs = [3, 1, "a"]
xs.pop()
assert set(xs) == {1, 3}
s = set(xs)
assert {1, 3} == s
assert s != {1, 2}
ys = [True, 2, "b"]
ys.pop()
assert set(ys) == {1, 2}
