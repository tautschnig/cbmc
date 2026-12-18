import math


def g(x: float, y: float) -> float:
    return math.fmod(x, y)


assert g(0.1, 0.01) == 3.469446951953614e-18
assert g(1e300, 1e-300) == 4.891554850853602e-301
