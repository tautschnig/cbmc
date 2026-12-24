f = frozenset({"a", "b"})
g = frozenset({1, 2})
assert not ("a" in f)
assert len(g) == 2
assert not isinstance(g, int)
assert isinstance(g, frozenset) and not isinstance(g, set)
assert isinstance({"a"}, set)
assert (g | {3}) == {1, 2, 3}
k = 0
try:
    g.add(3)
except AttributeError:
    k = 1
assert k == 1
