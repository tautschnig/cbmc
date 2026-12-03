n = 0


def f() -> int:
    global n
    n += 1
    return 3


def g(c: bool, x, y):
    return x if c else y


v = g(True, "a", 1)
ok = False
try:
    v < 3
except TypeError:
    ok = True
assert ok
w = g(True, 2 ** 53 + 1, "x")
assert not (w > 2 ** 53)
u = g(True, 2.5, 1)
assert u < f()
assert n == 1
s = g(True, "a", 1)
assert s < "b"
