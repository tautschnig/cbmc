class C:
    def __init__(self, l: list):
        self.l = l
a = [0]
c = C(a)
c.l.append(1)
assert len(a) == 1
