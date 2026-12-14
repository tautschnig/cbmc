class Real:
    attr = 1


class Dummy:
    pass


Real = Dummy
r = Real()
assert not isinstance(r, Dummy)
