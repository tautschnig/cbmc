import math


def f(l, x: float) -> None:
    l.append(math.sqrt(x))


a = [0]
f(a, 0.25)
assert a[1] == 0.5
