class V:
    def __init__(self, x):
        self.x = x


class P:
    x: int

    def __init__(self):
        self.x = 5


class Q:
    x: str

    def __init__(self):
        self.x = "s"


def f(x):
    if x > 0:
        return V(x)
    return None


u = f(1)
w = f(2)
assert u.x == 1 and w.x == 2 and u is not w
vs = [Q(), P(), 1]
assert vs[0].x == "s" and vs[1].x == 5
