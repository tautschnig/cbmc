def is_unset(a: int, x: float = None) -> bool:
    return x is None


class Cell:
    def __init__(self, v: int = None) -> None:
        self.v = v


assert is_unset(1)
assert not is_unset(1, 2.5)
assert Cell().v is None
assert Cell(2).v == 2
assert Cell().v == 0
