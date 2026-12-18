import math


def g(x: float, y: float) -> float:
    return math.remainder(x, y)


assert not (g(7.5, 2.0) == -0.5)
