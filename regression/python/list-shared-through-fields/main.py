class C:
    def __init__(self, l: list):
        self.l = l

    def get(self) -> list:
        return self.l

    def reset(self) -> None:
        self.l = []


class D(C):
    def add(self, v: int) -> None:
        self.l.append(v)


class K:
    def ident(self, l: list) -> list:
        return l


a = [0]
c = C(a)
c.l.append(1)
assert a == [0, 1]
c.get().append(2)
assert a == [0, 1, 2]
x = c.l
x.append(3)
assert len(a) == 4
c.reset()
c.l.append(9)
assert a == [0, 1, 2, 3]
cs = []
for i in range(3):
    cs.append(C([i]))
cs[1].l.append(7)
assert cs[0].l == [0]
assert cs[1].l == [1, 7]
d = D(a)
d.add(5)
assert a[-1] == 5
b = K().ident(a)
b.append(6)
assert a[-1] == 6
