xs = [1]


def f():
    xs.append(2)
    return 0


def g(a, b):
    return a


v = len(xs) + f()
assert v == 2
c = len(xs) < f() + 3
assert c
assert g(len(xs), f()) == 3
t = (len(xs), f())
assert t[0] == 4
ys = [len(xs), f()]
assert ys[0] == 5
ok = len(xs) == 6 and f() == 0
assert ok and len(xs) == 7
