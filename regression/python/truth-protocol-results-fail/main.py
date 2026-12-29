class BadB:
    def __bool__(self):
        return 1


class NegL:
    def __len__(self):
        return -1


class L:
    def __init__(self, n):
        self.n = n

    def __len__(self):
        return self.n


vs = [BadB(), NegL(), 3]
k = 0
try:
    bool(BadB())
except TypeError:
    k += 1
try:
    if NegL():
        pass
except ValueError:
    k += 1
try:
    not vs[0]
except TypeError:
    k += 1
try:
    [x for x in [vs[1]] if x]
except ValueError:
    k += 1
assert not (k == 4)
assert not L(0) and bool(L(2))
