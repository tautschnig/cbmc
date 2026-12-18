def f(n: int) -> float:
    return float(n)


assert not (f(2**70) == 1180591620717411303424.0)
