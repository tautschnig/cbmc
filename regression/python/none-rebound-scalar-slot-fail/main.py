def largest(n: int):
    best = None
    for i in range(n):
        if best is None or i > best:
            best = i
    return best


def clear(c: bool):
    x = 5
    if c:
        x = None
    return x


g = 7
g = None
assert g is None
assert largest(0) is None
assert largest(3) == 2
assert largest(3) == 1
assert clear(True) is None
assert clear(False) == 5
