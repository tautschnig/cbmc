class C:
    def __init__(self):
        self.v = 3


class E:
    pass


def same(x):
    return x


def ident(x):
    return x


def pick(c: bool):
    if c:
        return [1]
    return "s"


assert same(C()).v == 3
assert ident(E()) != ident(E())
assert pick(False) == "s"
assert pick(True) == [1]
