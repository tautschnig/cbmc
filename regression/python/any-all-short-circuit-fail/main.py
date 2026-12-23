log = []


def f(x):
    log.append(x)
    return x


xs = [0, 1, 2, 3]
assert any(f(v) > 1 for v in [0, 2, 3])
assert not (log == [0, 2])
log.clear()
assert not all(f(v) < 1 for v in xs)
assert log == [0, 1]
log.clear()
assert any(1 // v > 0 for v in [1, 0])
assert any((n := v) > 1 for v in [0, 2, 3]) and n == 2
assert any(v for v in ["", "a"]) and not all(v for v in [[1], []])
