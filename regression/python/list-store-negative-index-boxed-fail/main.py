class Box:
    def __init__(self) -> None:
        self.items = [1, 2]


def set_last(ys, v: int) -> None:
    ys[-1] = v


b = Box()
b.items[-1] = 5
assert b.items[1] == 5 and b.items[0] == 1

xs = [1, 2]
set_last(xs, 7)
assert xs[1] == 7 and xs[0] == 1
assert xs[1] == 2

raised = False
try:
    set_last([], 1)
except IndexError:
    raised = True
assert raised
