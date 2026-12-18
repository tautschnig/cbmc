import math


def g(xs: list[float]) -> float:
    return sum(xs)


def h(xs: list[float], s: float) -> float:
    return sum(xs, s)


def anyv(*xs):
    return sum(xs)


assert not (sum([0.1] * 10) == 1.0)
assert g([0.1] * 10) == 1.0
assert g([1e100, 1.0, -1e100]) == 1.0
assert sum([0.1, 0.2, 0.3]) == 0.6
assert h([0.1, 0.2], 0.5) == 0.8
assert math.isinf(g([1e308, 1e308, -1e308]))
assert math.isnan(g([1.0, float("inf"), -float("inf")]))
assert anyv(1, 0.1, 0.2) == 1.3
assert anyv(0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1) == 1.0
assert anyv(1, 2, 3) == 6
assert sum([1, 2], 3) == 6
