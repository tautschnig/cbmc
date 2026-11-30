def best_of(f, xs: list[int]):
    best = 5
    for x in xs:
        v = f(x)
        if v > 100:
            best = None
        elif best is not None and v > best:
            best = v
    return best

assert best_of(lambda x: x * 2, [1, 4]) == 8
assert best_of(lambda x: x * 200, [1]) is None
assert best_of(lambda x: x * 2, [1, 4]) is None
