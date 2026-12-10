class Pt:
    v = 1

    def get(self):
        return 1


p = Pt()
a = Pt.v


class Pt(Pt):
    v = 2

    def get(self):
        return super().get() + 1


def f(n):
    return n


x = f(3)


def f(n):
    return n * 2


def outer():
    def h():
        return 1

    k = h()

    def h():
        return 2

    return k * 10 + h()


assert p.get() == 1
assert Pt().get() == 2
assert a * 10 + Pt.v == 12
assert x == 3
assert f(3) == 6
assert outer() == 12
