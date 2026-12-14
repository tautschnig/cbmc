def f(a):
    s = {1, 2}
    s.add(5)
    return a in s


assert f(1) and f(5) and not f(3) and f(True)
assert not f(False)
