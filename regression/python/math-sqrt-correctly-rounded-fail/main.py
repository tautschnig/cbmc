import math


def f(x: int) -> float:
    return math.sqrt(x)


def g(x: float) -> float:
    return math.sqrt(x)


assert not (f(7) > 2.6)
assert f(7) == 2.6457513110645907
assert f(16) == 4.0
assert g(2.0) * g(2.0) != 2.0
assert g(0.25) == 0.5
assert g(0.0) == 0.0
bad = False
try:
    g(-1.0)
except ValueError:
    bad = True
assert bad
