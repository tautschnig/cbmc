n = 1
def g() -> int:
    global n
    n = n * 2
    return n
def h() -> int:
    global n
    n = n + 1
    return n
def f(a: int, b: int) -> int:
    return a * 10 + b
assert f(g(), h()) == 23
