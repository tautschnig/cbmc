def f(c: int):
    if c == 0:
        return [1]
    return 1


def raises(c: int) -> bool:
    try:
        hash(f(c))
        return False
    except TypeError:
        return True


assert not raises(0)
