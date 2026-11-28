def gen():
    yield 1
    yield 2
    yield 3
g = gen()
for x in g:
    if x == 1:
        break
assert next(g) == 2
for y in g:
    pass
assert y == 3
