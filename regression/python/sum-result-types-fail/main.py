def g(xs: list[float]):
    return sum(xs)


def h(xs: list[float]) -> str:
    return str(sum(xs))


assert isinstance(g([]), int)
assert h([]) == "0.0"
assert str(g([1.5, 2.0])) == "3.5"
assert sum([1, 2], 0.5) == 3.5
assert str(sum([True, True])) == "2"
assert isinstance(sum([1, 2], 0.5), float)
assert str(sum([], 0.0)) == "0.0"
assert sum([], True) is True
assert sum([0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1], True) == 2.000000000000001
assert sum([1.5, 2], 1) == 4.5
