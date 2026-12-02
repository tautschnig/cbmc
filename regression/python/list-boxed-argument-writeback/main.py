def m(l) -> None:
    l.append("s")


def k(a: list) -> None:
    m(a)


def f(k: int = 4) -> int:
    return k


fs = [m]
q = [0]
k(q)
assert q[1] == "s"
r = [1]
k(r)
assert len(r) == 2
