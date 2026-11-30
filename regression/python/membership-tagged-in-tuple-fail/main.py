def label(c: bool):
    return "y" if c else 3


def depth(n: int):
    if n > 0:
        a = depth(n - 1)
        if a in ("x", "y"):
            return a
    return None


a = label(True)
b = label(False)
assert a in ("x", "y")
assert b not in ("x", "y")
assert b in (3, 4)
assert a not in (3, 4)
assert a in ("y", 3)
assert depth(2) is None
assert b in ("x", "y")
