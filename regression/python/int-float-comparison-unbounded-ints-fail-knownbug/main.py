def gt(n: int, x: float) -> bool:
    return n > x


def eq(n: int, x: float) -> bool:
    return n == x


assert not (2**53 + 1 > 2.0**53)
