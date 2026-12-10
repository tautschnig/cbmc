class E:
    def __eq__(self, o):
        return True


def raises(f):
    try:
        f()
        return False
    except TypeError:
        return True


v = [[1], 2, "a"]
assert raises(lambda: dict([(v[0], 1)]))
w = [(E(), 1), 2]
assert raises(lambda: hash(w[0]))
x = [E(), 2]
assert raises(lambda: {(x[0], 1)})
d = dict([(v[2], 1), (v[1], 2)])
assert d["a"] == 1
assert d[2] == 1
