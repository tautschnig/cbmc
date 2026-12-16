def attr_error(f):
    try:
        f()
        return False
    except AttributeError:
        return True


def type_error(f):
    try:
        f()
        return False
    except TypeError:
        return True


vs = [(1, 2, 1), (3, 4, 5)]
t = vs[0]
assert t.count(1) == 2 and t.count(7) == 0
assert attr_error(lambda: t.pop())
assert attr_error(lambda: t.copy())
s = "abca"
assert s.count("a") == 2
assert type_error(lambda: s.count(1))
assert type_error(lambda: s.find(2.5))
