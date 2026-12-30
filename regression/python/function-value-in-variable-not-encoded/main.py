fs = [lambda: i for i in range(3)]
r = [f() for f in fs]
assert r == [2, 2, 2]
