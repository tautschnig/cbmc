def g(c: bool, x, y):
    return x if c else y


def total(x: float, n: int):
    return sum([x, n])


v = g(True, 2.5, 1)
w = g(False, 2.5, 7)
t = g(True, True, 1.5)
assert round(v) == 2
assert round(w) == 7
assert str(v) == "2.5"
assert str(t) == "True"
assert str(1 == 1) == "True"
assert max(v, 1) == 2.5
assert str(max(1, 0.5)) == "1"
assert max(2 ** 53 + 1, 0.5) == 2 ** 53 + 1
assert max("a", "b") == "b"
assert str(max(True, 1)) == "True"
assert total(2.5, 7) == 9.5
assert sum([True, 2]) == 3
