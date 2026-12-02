def first(a: list) -> None:
    later(a)


def later(l) -> None:
    l.append("s")


def m(l) -> None:
    l.append(2.5)


def k(a: list) -> None:
    m(a)


def f(k: int = 4) -> int:
    return k


p = [0]
first(p)
assert p[1] == "s"
q = [0]
k(q)
assert q[1] == 2.5
