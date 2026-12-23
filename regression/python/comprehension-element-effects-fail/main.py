log = []


def f(x):
    log.append(x)
    return x


xs = [0, 1, 2, 3]
v = 100
assert [f(v) for v in [1, 2]] == [1, 2]
assert not (log == [1, 2])
log.clear()
assert [f(v) for v in xs if v > 1] == [2, 3]
assert log == [2, 3]
log.clear()
assert [f(v) for v in [f(5), f(6)]] == [5, 6]
assert log == [5, 6, 5, 6]
log.clear()
assert sum(f(v) for v in xs) == 6
assert log == xs
assert [(t := w) for w in [7, 8]] == [7, 8]
assert t == 8
assert v == 100
