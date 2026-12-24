xs = {1}
ys = xs
ys.add(2)
assert not (len(xs) == 2)
zs = ys
zs |= {3}
assert xs == {1, 2, 3}
