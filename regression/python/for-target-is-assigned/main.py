class C:
    def __init__(self):
        self.x = 0

    def run(self) -> int:
        for self.x in [3, 4]:
            pass
        return self.x


ps = [((1, 2), 3), ((4, 5), 6)]
a = 0
for (a, b), c in ps:
    pass
assert a == 4
assert b + c == 11
for i, (u, v) in enumerate([(7, 8)]):
    assert v == 8
for k, (x, y) in {"k": (1, 2)}.items():
    assert y == 2
assert C().run() == 4
xs = [0, 0]
for xs[0] in [5, 6]:
    pass
assert xs == [6, 0]
d = {}
for d["k"] in [1, 2]:
    pass
assert d["k"] == 2
