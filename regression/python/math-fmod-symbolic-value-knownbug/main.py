import math


def g(x: float, y: float) -> float:
    return math.fmod(x, y)


assert g(7.5, 2.0) == 1.5
assert g(-7.5, 2.0) == -1.5
