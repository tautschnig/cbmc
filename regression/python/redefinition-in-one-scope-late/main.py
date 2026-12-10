class Pt:
    def get(self):
        return 1


def mk():
    return Pt()


a = mk()


class Pt:
    def get(self):
        return 2


b = mk()
assert a.get() == 1
assert b.get() == 2
