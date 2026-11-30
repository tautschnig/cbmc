class Box:
    def __init__(self) -> None:
        self.items = []

    def __enter__(self):
        return self.items

    def __exit__(self, *a):
        return False


def fails():
    yield 1
    raise KeyError("k")


def guarded():
    try:
        x = int("q")
    except ValueError:
        x = 7
    yield x
    with Box() as c:
        c.append(1)
    yield len(c)


seen = []
try:
    for v in fails():
        seen.append(v)
    else:
        seen.append(99)
except KeyError:
    seen.append(-1)
assert seen == [1, -1]
assert 99 in seen

r = []
for v in guarded():
    r.append(v)
assert r == [7, 1]
