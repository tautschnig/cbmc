import math


def g(x: float, y: float) -> float:
    return math.fmod(x, y)


assert not (g(7.5, 2.0) == 1.5)
