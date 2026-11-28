def gen():
    yield 1
    raise ValueError("not reached when only one item is consumed")
g = gen()
assert next(g) == 1
