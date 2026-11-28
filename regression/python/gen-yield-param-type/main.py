def rep(o):
    yield o
    yield o
r = rep("x")
y = next(r)
assert y == "x"
def half(x: float):
    yield x / 2
assert next(half(3.0)) == 1.5
