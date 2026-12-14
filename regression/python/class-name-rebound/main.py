class Real:
    attr = 1

    def get(self):
        return self.attr


class Dummy:
    k = 2


r0 = Real()
assert r0.get() == 1
Real = Dummy
r = Real()
assert isinstance(r, Dummy) and r.k == 2
assert not isinstance(r0, Dummy)
Alias = Dummy
assert isinstance(Alias(), Dummy)
