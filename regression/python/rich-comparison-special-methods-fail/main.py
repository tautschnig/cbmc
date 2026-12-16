class V:
    def __init__(self, x):
        self.x = x

    def __eq__(self, o):
        return isinstance(o, V) and self.x == o.x

    def __lt__(self, o):
        return self.x < o.x

    def __bool__(self):
        return self.x != 0

    def __contains__(self, v):
        return v == self.x


class W(V):
    def __gt__(self, o):
        return True


class E(W):
    pass


class N:
    pass


def type_error(f):
    try:
        f()
        return False
    except TypeError:
        return True


assert V(1) == V(1) and V(1) != V(2) and not (V(1) == 3)
assert not (V(5) < W(1))
assert V(2) > V(1) and not (V(1) > V(2))
n = N()
assert n == n and n != N()
assert type_error(lambda: N() < N())
e = E(0)
assert not e and not bool(e) and E(3)
assert 3 in E(3) and 4 not in E(3)
vs = [V(1), N(), 3]
assert vs[0] == V(1) and vs[1] != vs[0] and vs[2] == 3
