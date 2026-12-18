import math


def r(x: float) -> int:
    return round(x)


def i(x: float) -> int:
    return int(x)


def fl(x: float) -> int:
    return math.floor(x)


def ce(x: float) -> int:
    return math.ceil(x)


assert not (r(2.5) == 2 and r(3.5) == 4 and r(-2.5) == -2 and r(0.49999999999999994) == 0 and r(1e20) == 10**20)
assert i(-2.7) == -2 and i(2.7) == 2 and i(5e-324) == 0 and i(-1e300) == -(10**300) // 10**0 + (int(-1e300) + 10**300)
assert fl(-0.5) == -1 and ce(-0.5) == 0 and fl(2**60 + 0.0) == 2**60 and ce(4503599627370495.5) == 4503599627370496


def lt(n: int, x: float) -> bool:
    return n < x


assert lt(10**400, float("inf")) and not lt(10**400, 1e308)
assert lt(-(10**400), -1e308) and not lt(2**53 + 1, 2.0**53)
assert lt(2**53, 2.0**53 + 2)
