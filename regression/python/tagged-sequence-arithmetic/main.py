def raises(f):
    try:
        f()
        return False
    except TypeError:
        return True


v = ["a", 1, [1], None, "b", 2]
assert v[0] + v[4] == "ab"
assert v[1] + v[5] == 3
assert v[2] + v[2] == [1, 1]
assert v[2] * v[5] == [1, 1]
assert v[5] * v[2] == [1, 1]
assert "c" + v[0] == "ca"
assert [5] + v[2] == [5, 1]
assert raises(lambda: v[0] + v[1])
assert raises(lambda: v[2] + v[0])
assert raises(lambda: v[3] + v[1])
assert raises(lambda: v[3] * 2)
rows = [[1], [1]]
assert rows[0] + rows[1] == [1, 1]
