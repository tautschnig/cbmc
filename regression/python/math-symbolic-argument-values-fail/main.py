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


assert not (sin_of(0.5) > 0.47)
