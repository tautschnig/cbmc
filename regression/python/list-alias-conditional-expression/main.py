def pick(a: list, b: list, c: bool) -> list:
    x = a if c else b
    x.append(9)
    return x


def add_or_fresh(l: list, c: bool) -> None:
    x = l if c else []
    x.append("s")


p = [1]
q = [2]
r = pick(p, q, True)
assert p == [1, 9]
assert q == [2]
r.append(3)
assert p == [1, 9, 3]
a = [0]
add_or_fresh(a, True)
assert len(a) == 2
add_or_fresh(a, False)
assert len(a) == 2
