class A:
    pass


class B:
    def __init__(self):
        self.v = 1


log = []


def g():
    log.append(1)
    return 0


class C(B):
    def __init__(self):
        self.w = (g(), super().__init__())


def ident(x):
    return x


a = A()
t = (g(), setattr(a, "y", 2))
assert len(log) == 1 and a.y == 2
c = C()
assert len(log) == 2 and c.v == 1
xs = [5, 6]
xs[0], xs[1] = ident(xs[1]), ident(xs[0])
assert xs == [6, 5]
vs = [7, "a"]
xs[0] = vs[0]
assert xs[0] == 7
