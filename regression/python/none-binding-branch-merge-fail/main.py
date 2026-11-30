def compare(c: bool) -> bool:
    best = 3
    if c:
        best = None
    try:
        r = 5 > best
    except TypeError:
        return False
    return r


assert compare(False)
assert not compare(False)
assert not compare(True)
