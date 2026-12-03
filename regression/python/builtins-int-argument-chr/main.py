def f(b: bool) -> str:
    return chr(b)


def g(c: bool, x, y):
    return x if c else y


assert f(True) == "\x01"
assert chr(g(False, 2.5, 97)) == "a"
assert round(g(False, 2.5, True)) == 1
ok = False
try:
    chr(g(True, "s", 97))
except TypeError:
    ok = True
assert ok
