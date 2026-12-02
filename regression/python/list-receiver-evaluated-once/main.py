class K:
    def __init__(self):
        self.n = 0
        self.l = [0]

    def get(self) -> list:
        self.n += 1
        return self.l

    def make(self) -> list:
        self.n += 1
        return [self.n]


calls = 0


def idx() -> int:
    global calls
    calls += 1
    return 1


k = K()
k.get().append(5)
assert k.n == 1
assert k.l == [0, 5]
k.make().append(5)
assert k.n == 2
xs = [[0], [1]]
xs[idx()].append(5)
assert calls == 1
assert xs[1] == [1, 5]
