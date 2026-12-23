def g(v):
    return v


def neg(x: int) -> int:
    return -x


def raises(k: int) -> bool:
    try:
        if k == 0:
            -"a"
        elif k == 1:
            ~1.5
        elif k == 2:
            abs([1])
        elif k == 3:
            -g("s")
        elif k == 4:
            abs(g((1, 2)))
        else:
            neg((1, 2))
        return False
    except TypeError:
        return True


g(1)
assert not (raises(0))
assert raises(1)
assert raises(2)
assert raises(3)
assert raises(4)
assert raises(5)
assert -g(2) == -2 and abs(g(-3)) == 3
