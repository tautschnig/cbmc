import math


def g(x: float, y: float) -> float:
    return math.fmod(x, y)


assert not (g(0.1, 0.01) == 3.469446951953614e-18)
