def gen():
    yield 0
    yield 1
c = gen()
assert next(c) == 0 and next(c) == 1
