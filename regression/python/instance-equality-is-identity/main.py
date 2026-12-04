class C:
    def __init__(self, v: int):
        self.v = v


class D:
    def __init__(self, v: int):
        self.v = v

    def __eq__(self, o):
        return self.v == o.v


def same(x: C) -> C:
    return x


a = C(1)
b = C(1)
c = a
assert a != b
assert not (a == b)
assert a == c
assert same(C(2)) != same(C(2))
assert same(a) == a
assert D(1) == D(1)
assert D(1) != D(2)
