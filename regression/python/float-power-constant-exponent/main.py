def f2(x: float) -> float:
    return x ** 2


def f3(x: float) -> float:
    return x ** 3


def f9(x: float) -> float:
    return x ** 9


assert f2(0.5) == 0.25
assert f2(3.0) == 9.0
assert f3(-2.0) == -8.0
assert f3(1.1) > 1.331
assert f3(1.1) <= 1.3310000000000006
assert f2(-1.5) > 0
assert f9(-4.898619485211566) <= -1624289.1784210417
assert f9(-4.898619485211566) >= -1624289.178421044
