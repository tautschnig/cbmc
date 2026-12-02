def lt(a, b) -> bool:
    return a < b


def le(a, b) -> bool:
    return a <= b


assert not lt("a", "b")
assert lt(2 ** 53, 2.0 ** 53 + 2)
assert not lt(2 ** 53 + 1, 2.0 ** 53)
assert le(True, 1.0)
assert not lt(1.0, True)
ok = False
try:
    lt(None, 1)
except TypeError:
    ok = True
assert ok
bad = False
try:
    lt(1, "a")
except TypeError:
    bad = True
assert bad
