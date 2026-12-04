def f(n: int) -> tuple:
    return (n, 1)


def g(t: tuple) -> int:
    return t[0] + t[1]


def three() -> tuple:
    return (1, 2, 3)


def empty(c: bool) -> tuple:
    if c:
        return (1, 2)
    return ()


t = f(5)
u = f(7)
assert t == (5, 1)
assert u == (7, 1)
assert t[0] == 5
assert t[-1] == 1
assert len(t) == 2
assert 1 in t
assert t
assert not empty(False)
a, b = t
assert a == 5
assert g((3, 4)) == 7
ps = []
ps.append((1, "a"))
ps.append((2, "b"))
x, y = ps[1]
assert x == 2
assert y == "b"
total = 0
for p, q in ps:
    total += p
assert total == 3
ok = False
try:
    c, d = three()
except ValueError:
    ok = True
assert ok
