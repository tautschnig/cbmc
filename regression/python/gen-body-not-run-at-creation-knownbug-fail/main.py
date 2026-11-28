started = []
def gen():
    started.append(True)
    yield 1
g = gen()
next(g)
assert len(started) == 0
