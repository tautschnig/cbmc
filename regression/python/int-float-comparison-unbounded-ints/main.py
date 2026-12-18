def gt(n: int, x: float) -> bool:
    return n > x


def eq(n: int, x: float) -> bool:
    return n == x


assert 2**53 + 1 > 2.0**53
assert gt(2**53 + 1, 2.0**53)
assert not eq(2**53 + 1, 2.0**53)
