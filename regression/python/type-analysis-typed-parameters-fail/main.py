def f(n, s, k=2):
    return len(s) * n + k


def g(x):
    return f(x, "ab")


assert g(3) == 7
