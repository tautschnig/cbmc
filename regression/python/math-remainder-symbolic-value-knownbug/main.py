import math


def g(x: float, y: float) -> float:
    return math.remainder(x, y)


assert g(7.5, 2.0) == -0.5
assert g(5.0, 2.0) == 1.0
