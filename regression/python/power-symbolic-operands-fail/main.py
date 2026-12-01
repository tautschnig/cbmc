def p(b: int, e: int):
    return b ** e


def root(x: float) -> float:
    return x ** 0.5


assert p(2, 20) == 1048576
assert p(3, 0) == 1
assert p(-2, 3) == -8
assert p(-1, 101) == -1
assert p(0, 5) == 0
assert p(1, 1000) == 1
assert p(2, -1) == 0.5
assert isinstance(p(2, 3), int)
assert isinstance(p(2, -2), float)
assert root(1.0) == 1.0
assert p(2, 20) == 1.0
