class C:
    def __init__(self, v: int):
        self.v = v


def same(x: C) -> C:
    return x


assert same(C(2)) == same(C(2))
