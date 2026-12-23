log = []


def f(x):
    log.append(x)
    return x


def neg(x):
    return -x


assert sorted([3, 1], key=f) == [1, 3]
assert not (log == [3, 1])
log.clear()
assert max([3, 1, 2], key=f) == 3 and min([3, 1, 2], key=f) == 1
assert len(log) == 6
assert sorted([3, 1, 2], key=neg) == [3, 2, 1]
assert sorted([3, 1, 2], key=neg, reverse=True) == [1, 2, 3]
assert sorted([(1, "b"), (0, "a")], key=lambda p: p[1]) == [(0, "a"), (1, "b")]
assert sorted([(1, "b"), (0, "a")], key=lambda p: p) == [(0, "a"), (1, "b")]
assert max([2, -5, 3], key=abs) == -5
k = 0
try:
    max([], key=f)
except ValueError:
    k = 1
assert k == 1
k = 0
try:
    sorted([3, 1], key=len)
except TypeError:
    k = 1
assert k == 1
