LOG = [0]


def f(n: int) -> tuple:
    LOG.append(n)
    return (n, n * 2)


def g() -> int:
    x, y = h(5)
    return x + y


def h(n: int) -> tuple:
    return (n, n * 2)


def k(n: int) -> tuple:
    if n > 0:
        return (n, [n])


a, b = f(5)
c, d = f(7)
assert LOG == [0, 5, 7]
assert a == 5
assert b == 10
assert c == 7
assert d == 14
assert g() == 15
p, q = k(3)
q.append(1)
assert q == [3, 1]
