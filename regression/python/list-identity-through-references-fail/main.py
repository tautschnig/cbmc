class C:
    def __init__(self, l: list):
        self.l = l


def same(x: list, y: list) -> bool:
    return x is y


a = [0]
b = [0]
c = C(a)
assert c.l is not a
assert c.l is not b
assert same(a, a)
assert not same(a, b)
