a = (1,)
b = (2, "x")
r = a + b
assert not (r == (1, 2, "x"))
assert len(r) == 3
c = 3 * a
assert c == (1, 1, 1)
