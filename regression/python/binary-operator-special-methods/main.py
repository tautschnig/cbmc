class V:
    def __init__(self, x):
        self.x = x

    def __add__(self, o):
        if isinstance(o, V):
            return V(self.x + o.x)
        if isinstance(o, int):
            return V(self.x + o)
        return NotImplemented

    def __radd__(self, o):
        if isinstance(o, int):
            return V(self.x + o + 100)
        return NotImplemented


class W(V):
    def __radd__(self, o):
        return V(-1)


class N:
    pass


def type_error(f):
    try:
        f()
        return False
    except TypeError:
        return True


a = V(1)
assert (a + V(2)).x == 3 and (a + 3).x == 4
assert (3 + a).x == 104
assert (a + W(2)).x == -1
assert type_error(lambda: a + "s") and type_error(lambda: N() + 1)
assert ("s" + W(2)).x == -1
vs = [V(1), W(2), 5, "q"]
assert (vs[0] + vs[1]).x == -1 and (vs[2] + vs[0]).x == 106
assert type_error(lambda: vs[3] + vs[0])
b = V(1)
b += 4
assert b.x == 5
t = vs[2]
assert (vs[0],) + (t,) == (vs[0], 5)
c = V(1)
c = c + V(1)
d = c
assert d.x == 2
