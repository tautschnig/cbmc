class C:
    def __init__(self, l: list):
        self.l = l
a = [0]
c = C(a)
assert len(c.l) == 2
