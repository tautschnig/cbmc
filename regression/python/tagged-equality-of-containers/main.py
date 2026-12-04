def f(n: int) -> tuple:
    return (n, 1)


def g(x):
    return x


t = f(5)
assert t == t
assert g(3) == g(3)
assert g("a") != g("b")
assert g(None) == g(None)
l = g([1])
assert l == l
