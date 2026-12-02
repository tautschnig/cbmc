def a() -> int:
    v = b(0)
    return 5 if v is None else 7


def b(x: int) -> int:
    if x == 0:
        return None
    return x


def c() -> list:
    return d(2)


def d(n: int) -> list:
    return [n, n]


def e() -> int:
    return f()


def f(k: int = 4) -> int:
    return k


def g() -> int:
    return h(1, 2)


def h(*xs) -> int:
    return len(xs)


def i(x) -> float:
    return j(x)


def j(y: float) -> float:
    return y / 2


assert a() == 7
assert c() == [2, 2]
assert e() == 4
assert g() == 2
assert i(3) == 1.5
