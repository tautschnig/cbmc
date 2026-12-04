def h(x):
    return x


h("s")
t = (3, 1, 2)
assert sum(t) == 6
assert sorted(t) == [1, 2, 3]
assert any(t)
assert all(t)
assert set(t) == {1, 2, 3}
assert list(enumerate(t))[1] == (1, 1)
assert list(zip(t, t))[0] == (3, 3)
b = h((3, 1, 2))
assert sum(b) == 6
assert min(b) == 1
assert max(b) == 3
assert sorted(b) == [1, 2, 3]
assert list(b) == [3, 1, 2]
assert list(reversed(b)) == [2, 1, 3]
c = h([3, 1, 2])
assert sum(c) == 6
assert min(c) == 1
assert list(c) == [3, 1, 2]
ok = False
try:
    sum(h(5))
except TypeError:
    ok = True
assert ok
