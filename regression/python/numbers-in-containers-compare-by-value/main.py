xs = [1.0, 2.5]
assert 1 in xs
assert 2 not in xs
assert 1 not in [1.5, 2.5]
ys = [1, 2, 3]
assert 2.0 in ys
assert True in ys
assert "1" not in ys
assert ys.count(2.0) == 1
assert ys.index(3.0) == 2
ys.remove(3.0)
assert ys == [1, 2]
assert (1, 2) != (1.5, 2)
assert (1, 2) == (1.0, 2)
ok = False
try:
    ys.index("a")
except ValueError:
    ok = True
assert ok
