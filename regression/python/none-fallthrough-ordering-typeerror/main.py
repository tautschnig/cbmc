def absolute(x: int) -> int:
    if x > 0:
        return x

r = absolute(-5)
ok = True
try:
    r < 3
except TypeError:
    ok = False
assert not ok
