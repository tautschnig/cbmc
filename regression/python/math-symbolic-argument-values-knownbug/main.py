import math


def sin_of(x: float) -> float:
    return math.sin(x)


def exp_of(x: float) -> float:
    return math.exp(x)


def log_of(x: float) -> float:
    return math.log(x)


def atan2_of(y: float, x: float) -> float:
    return math.atan2(y, x)


def hypot_of(x: float, y: float) -> float:
    return math.hypot(x, y)


def pow_of(x: float, y: float) -> float:
    return math.pow(x, y)


assert sin_of(0.5) > 0.47
assert exp_of(2.0) > 7.0
assert log_of(2.0) < 0.7
assert atan2_of(1.0, -1.0) > 1.57
assert hypot_of(3.0, 4.0) == 5.0
assert pow_of(3.0, 2.0) == 9.0
