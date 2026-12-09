import m2
from m2 import scale as sc


def scale(x):
    return 100


class K:
    def v(self):
        return "main"


assert m2.scale(1) == 3
assert sc(2) == 6
assert scale(1) == 100
assert m2.make().v() == "m2"
assert K().v() == "main"
assert isinstance(m2.make(), m2.K)
