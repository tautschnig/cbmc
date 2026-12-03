def as_float(x: float) -> bool:
    return x == 2 ** 53 + 1


def text(x: int) -> str:
    return str(x)


def big() -> float:
    return 2 ** 53 + 1


def flag() -> int:
    return True


def last(x: float, n: int):
    return n


class C:
    def __init__(self, x: float):
        self.x = x


v: float = 0
assert not as_float(2 ** 53 + 1)
assert text(True) == "True"
assert big() == 2 ** 53 + 1
assert str(flag()) == "True"
assert str(last(0.5, 3)) == "3"
assert C(2 ** 53 + 1).x == 2 ** 53 + 1
assert str(v) == "0"
