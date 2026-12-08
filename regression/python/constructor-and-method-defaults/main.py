class A:
    def __init__(self, a, b=2, s="s"):
        self.x = a + b
        self.s = s

    def m(self, x=1):
        return x

    def k(self, a, b=2, *, c=3):
        return a + b + c


class B:
    def m(self, x=5):
        return x


a = A(1)
assert a.x == 3
assert a.s == "s"
assert A(1, 4).x == 5
assert A(1, s="t").s == "t"
assert A(1).m() == 1
assert B().m() == 5
assert A(0).k(1) == 6


def f(a, *args, c=3, **kw):
    return a + c + len(args) + len(kw)


assert f(1) == 4
assert f(1, 2, z=1) == 6
