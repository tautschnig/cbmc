def f(x: int) -> bool:
    return x == 1


def g(c: bool):
    return True if c else 2


def h(x: float) -> float:
    return x + 0.5


v = g(True)
assert not f(v)
assert h(v) == 1.5
w = g(False)
assert not f(w)
