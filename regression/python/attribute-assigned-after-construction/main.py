class A:
    def __init__(self):
        self.x = 1

    def set(self):
        self.y = 2


class B(A):
    def __init__(self):
        self.w = 4


def read_y(a):
    try:
        return a.y
    except AttributeError:
        return -1


a = A()
assert read_y(a) == -1 and not hasattr(a, "y")
a.set()
assert a.y == 2 and hasattr(a, "y") and read_y(a) == 2
b = B()
assert not hasattr(b, "x")
setattr(b, "x", 7)
assert b.x == 7
delattr(b, "x")
assert not hasattr(b, "x")
