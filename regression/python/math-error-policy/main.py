import math
from math import fmod, log


def g(x: float) -> float:
    return math.exp(x)


def h(x: float, y: float) -> float:
    return fmod(x, y)


nan = float("nan")
inf = float("inf")
k = 0
try:
    math.exp(1000.0)
except OverflowError:
    k = 1
assert k == 1
k = 0
try:
    g(1000.0)
except OverflowError:
    k = 1
assert k == 1
k = 0
try:
    math.sin(inf)
except ValueError:
    k = 1
assert k == 1
assert math.isnan(math.log(nan))
assert math.isnan(math.sqrt(nan))
assert math.exp(-inf) == 0.0
assert math.atan(inf) > 1.57
assert log(8.0, 2.0) == 3.0
assert h(0.5, 8.0) == 0.5
assert -2.0 < h(-7.5, 2.0) <= 0.0
assert g(0.5) >= 1.0
assert math.copysign(1.0, -0.0) == -1.0
k = 0
try:
    math.pow(10.0, 400.0)
except OverflowError:
    k = 1
assert k == 1
k = 0
try:
    math.log(8.0, 1.0)
except ZeroDivisionError:
    k = 1
assert k == 1
