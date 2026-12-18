import math
from math import floor, degrees, gamma


def bare_floor(x: float) -> int:
    return floor(x)


def bare_degrees(x: float) -> float:
    return degrees(x)


def g(x: float) -> float:
    return math.gamma(x)


def err(k: int, x: float) -> int:
    try:
        if k == 0:
            math.gamma(x)
        elif k == 1:
            math.lgamma(x)
        else:
            math.trunc(x)
        return 0
    except ValueError:
        return 1
    except OverflowError:
        return 2


assert gamma(5.0) == 24.0 and g(5.0) == 24.0
assert not (err(0, -2.0) == 1 and err(0, 0.0) == 1 and err(0, 172.0) == 2)
assert err(1, -3.0) == 1 and err(1, 1e306) == 2 and math.lgamma(2.0) == 0.0
assert err(2, float("nan")) == 1 and err(2, float("inf")) == 2
assert bare_floor(-2.5) == -3
assert math.floor(10**15 + 1) == 10**15 + 1
assert math.copysign(1.0, math.fabs(-0.0)) == 1.0
assert math.ulp(1.7976931348623157e308) == 1.99584030953472e292
assert math.isinf(bare_degrees(1e308))
assert math.degrees(0.1) == 5.729577951308233
k = 0
try:
    math.fmax(1.0, 2.0)
except AttributeError:
    k = 1
assert k == 1
