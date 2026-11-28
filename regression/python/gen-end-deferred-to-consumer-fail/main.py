def gen():
    yield 1
    raise ValueError("after")
for x in gen():
    pass
