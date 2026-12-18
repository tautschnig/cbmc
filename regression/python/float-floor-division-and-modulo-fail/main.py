import math


def fd(x: float, y: float) -> float:
    return x // y


def md(x: float, y: float) -> float:
    return x % y


def dv(x: float, y: float):
    return divmod(x, y)


assert md(7.5, 2.0) == 1.5
assert md(-7.5, 2.0) == 0.5
assert md(7.5, -2.0) == -0.5
assert fd(7.5, 2.0) == 3.0 and fd(-7.5, 2.0) == -4.0
assert not (math.copysign(1.0, fd(-0.0, 1.0)) == -1.0)
assert math.copysign(1.0, md(-0.0, 1.0)) == 1.0
assert math.isinf(fd(1e300, 1e-300))
assert md(-5.0, float("inf")) == float("inf")
assert fd(-5.0, float("inf")) == -1.0
assert math.isnan(md(float("inf"), 2.0))
q, r = dv(7.5, -2.0)
assert q == -4.0 and r == -0.5
assert 0.1 % 0.01 == 3.469446951953614e-18 and -0.0 // 1.0 == 0.0 and math.copysign(1.0, -0.0 // 1.0) == -1.0
assert divmod(0.1, 0.01) == (10.0, 3.469446951953614e-18)
k = 0
try:
    divmod(1.0, -0.0)
except ZeroDivisionError:
    k = 1
assert k == 1
