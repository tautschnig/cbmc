def f(c: int):
    if c == 0:
        return [1]
    if c == 1:
        return {"a": 1}
    if c == 2:
        return (1, [2])
    return 1


def raises(c: int) -> bool:
    try:
        hash(f(c))
        return False
    except TypeError:
        return True


assert raises(0)
assert raises(1)
assert raises(2)
assert not raises(3)
ok = False
try:
    s = {f(0)}
except TypeError:
    ok = True
assert ok
d = {}
ok = False
try:
    d[f(0)] = 1
except TypeError:
    ok = True
assert ok
d[f(3)] = 2
assert d[1] == 2
log = []


def k():
    log.append("k")
    return f(3)


def v():
    log.append("v")
    return 3


d[k()] = v()
assert log == ["v", "k"]
assert d[1] == 3
