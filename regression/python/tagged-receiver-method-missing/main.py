v = [{"a": 1}, "s", [1]]


def raises(f):
    try:
        f()
        return False
    except AttributeError:
        return True


assert raises(lambda: v[1].append(1))
assert raises(lambda: v[0].append(1))
assert raises(lambda: v[2].keys())
assert raises(lambda: v[1].pop())
v[2].append(2)
assert v[2] == [1, 2]
