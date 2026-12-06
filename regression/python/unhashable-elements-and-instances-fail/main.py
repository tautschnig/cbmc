def f(c: bool):
    return [1] if c else 1


ok = False
try:
    s = set([f(True)])
except TypeError:
    ok = True
assert not ok
