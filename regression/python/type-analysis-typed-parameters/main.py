def f(n, s, k=2):
    return len(s) * n + k


def g(x):
    return f(x, "ab")


assert g(3) == 8
assert f(1, "x", 5) == 6
