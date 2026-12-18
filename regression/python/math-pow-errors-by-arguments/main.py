import math


def g(x: float, y: float) -> float:
    return math.pow(x, y)


def err(x: float, y: float) -> int:
    try:
        g(x, y)
        return 0
    except ValueError:
        return 1
    except OverflowError:
        return 2


r = g(3.0, 2.0)
assert r >= 0.0
assert g(2.0, 0.0) == 1.0
assert err(10.0, 400.0) == 2
assert err(-8.0, 0.5) == 1
assert err(0.0, -1.0) == 1
assert err(-2.0, 3.0) == 0
