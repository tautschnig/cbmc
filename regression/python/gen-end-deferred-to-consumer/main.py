def gen():
    yield 1
    yield 2
    raise KeyError("k")
g = gen()
assert next(g) == 1
caught = False
try:
    next(g)
    next(g)
except KeyError:
    caught = True
assert caught
n = 0
for x in gen():
    n += x
    if n == 1:
        break
assert n == 1
total = 0
try:
    for x in gen():
        total += x
    else:
        total = 100
except KeyError:
    total += 10
assert total == 13
def first(k: int) -> int:
    h = gen()
    for x in h:
        if x == k:
            return x
    return 0
assert first(2) == 2
