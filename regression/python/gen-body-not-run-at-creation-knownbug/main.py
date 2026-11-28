started = []
def gen():
    started.append(True)
    yield 1
g = gen()
assert len(started) == 1
