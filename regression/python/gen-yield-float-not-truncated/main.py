def g(x: float):
    yield x / 2
v = next(g(3.0))
assert v == 1
