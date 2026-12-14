class Box:
    def __init__(self, v):
        self.v = v
        if v < 0:
            self.v = 0
            return None


class Bad:
    def __init__(self):
        return 5


assert Box(3).v == 3 and Box(-1).v == 0
try:
    Bad()
    r = 0
except TypeError:
    r = 1
assert r == 1
