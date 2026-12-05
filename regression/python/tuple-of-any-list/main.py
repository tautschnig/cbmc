def h(x):
    return x


def build(n: int) -> tuple:
    xs = []
    for i in range(n):
        xs.append(i)
    return tuple(xs)


h("s")
t = build(3)
assert t == (0, 1, 2)
assert len(t) == 3
assert t[2] == 2
xs = [1]
u = tuple(xs)
xs.append(2)
assert u == (1,)
ys = [1, 2]
ys.pop()
v = tuple(ys)
assert v != (1, 2)
assert v.index(1) == 0
w = h((1, 2, 1))
assert w.count(1) == 2
assert w.index(2) == 1
assert tuple(h([3, 4])) == (3, 4)
