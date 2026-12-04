def f(n: int) -> tuple:
    return (n, 1)


t = f(5)
u = f(7)
assert t[0] == 7
