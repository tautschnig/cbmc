import math


def f(l, x: float) -> None:
    l.append(math.floor(x))


a = [0]
f(a, 2.25)
assert a[1] == 2
