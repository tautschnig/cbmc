import mm


def g():
    def f(x):
        return -1

    return mm.f(1), f(0)


r = g()
assert r[0] == -1
