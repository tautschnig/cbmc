class P:
    def __eq__(self, o):
        return True


def f(c: int):
    if c == 0:
        return [1]
    if c == 1:
        return P()
    return 1


def raises(c: int, how: int) -> bool:
    try:
        if how == 0:
            set([f(c)])
        else:
            hash(f(c))
        return False
    except TypeError:
        return True


assert raises(0, 0)
assert not raises(2, 0)
assert raises(1, 1)
assert not raises(2, 1)
